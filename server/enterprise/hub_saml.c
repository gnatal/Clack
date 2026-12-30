#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "enterprise/admin_api.h"
#include "enterprise/saml/saml_request.h"
#include "enterprise/saml/saml_response.h"
#include "enterprise/sso_internal.h"
#include "hub/hub_ctx.h"
#include "net/sso_callback.h"
#include "ops/hub_http.h"

#define SAML_SECRET_BYTES   32u
#define SAML_SECRET_CHARS   43u
#define SAML_ID_CHARS       (SAML_SECRET_CHARS + 1u)
#define SAML_PATH_MAX_BYTES 16u
#define SAML_ACS_URL_BYTES  (HUB_MAX_SAML_BASE_BYTES + SAML_PATH_MAX_BYTES)
#define SAML_REDIRECT_BYTES 64u
#define SAML_BASE64_CAP     98304u

typedef enum {
    SAML_LOGIN_FREE,
    SAML_LOGIN_AT_PROVIDER,
    SAML_LOGIN_HAS_CODE,
    SAML_LOGIN_HAS_TICKET,
} SamlLoginStage;

typedef struct {
    SamlLoginStage stage;
    int64_t expires_ms;
    char request_id[SAML_ID_CHARS + 1];
    char secret[SAML_SECRET_CHARS + 1];
    char redirect_uri[SAML_REDIRECT_BYTES];
    char client_state[PROTO_MAX_SSO_NONCE_BYTES + 1];
    char nonce[PROTO_MAX_SSO_NONCE_BYTES + 1];
    char challenge[SAML_SECRET_CHARS + 1];
    SamlIdentity identity;
} SamlLogin;

struct HubSaml {
    SamlKeys *keys;
    int64_t keys_mtime_s;
    char acs_url[SAML_ACS_URL_BYTES];
    TokenBucket verify_bucket;
    SamlLogin logins[HUB_SAML_MAX_LOGINS];
};

typedef struct {
    char text[SAML_BASE64_CAP];
    uint8_t xml[SAML_MAX_XML_BYTES];
} SamlScratch;

static const RateLimit VERIFY_RATE = {.burst = HUB_SAML_VERIFY_BURST, .per_second = HUB_SAML_VERIFY_PER_SECOND};

_Static_assert(HUB_MAX_SAML_BASE_BYTES + SAML_PATH_MAX_BYTES <= PROTO_MAX_SSO_URL_BYTES,
               "the client accepts the URLs built from public_url");
_Static_assert(SAML_MAX_VALUE_BYTES <= OIDC_MAX_CLAIM_BYTES, "a SAML identity fits the claims");
_Static_assert(SAML_REDIRECT_URL_BYTES + 512u <= HUB_ADMIN_RESPONSE_BYTES, "a redirect fits one response");

static ErrCode saml_load_keys(HubSaml *saml, const char *path) {
    char *pem = NULL;
    size_t len = 0;
    SamlKeys *fresh = NULL;
    int64_t mtime_s = hub_sso_file_mtime(path);
    ErrCode err = hub_sso_read_file(path, &pem, &len);
    if (err == ERR_OK) {
        err = saml_keys_parse(str_make(pem, len), &fresh);
    }
    free(pem);
    pem = NULL;
    if (err != ERR_OK) {
        return err;
    }
    saml_keys_free(&saml->keys);
    saml->keys = fresh;
    saml->keys_mtime_s = mtime_s;
    LOG_INFO("saml: loaded %zu signing certificates", saml_keys_count(fresh));
    return ERR_OK;
}

static bool saml_config_is_valid(const HubSsoConfig *c) {
    StrSlice idp = str_from_cstr(c->saml.idp_url);
    bool is_idp_secure = hub_http_has_prefix(idp, "https://") || hub_http_has_prefix(idp, "http://127.0.0.1:");
    bool is_idp_plain = strchr(c->saml.idp_url, '#') == NULL && strchr(c->saml.idp_url, ' ') == NULL;
    return c->issuer[0] != '\0' && c->client_id[0] != '\0' && c->saml.certificate_path[0] != '\0' && is_idp_secure &&
           is_idp_plain && hub_sso_url_is_valid(c->saml.public_url);
}

ErrCode hub_saml_init(Hub *hub) {
    HubSsoConfig *c = &hub->config.sso;
    if (!saml_is_available()) {
        LOG_ERROR("saml: this build has no SAML support (it needs libxml2 and OpenSSL)");
        return ERR_CONFIG;
    }
    if (!saml_config_is_valid(c)) {
        LOG_ERROR("saml: [sso] issuer and client_id, and [saml] certificate_file, https idp_url and public_url are "
                  "required");
        return ERR_CONFIG;
    }
    HubSaml *saml = calloc(1, sizeof(*saml));
    if (saml == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    hub->admin.saml = saml;
    ErrCode err = saml_load_keys(saml, c->saml.certificate_path);
    if (err != ERR_OK) {
        LOG_ERROR("saml: could not load the certificates (PEM, RSA of 2048 bits or more, or P-256): %s", err_str(err));
        return ERR_CONFIG;
    }
    rate_bucket_init(&saml->verify_bucket, &VERIFY_RATE, link_now_ms());
    snprintf(saml->acs_url, sizeof(saml->acs_url), "%s/saml/acs", c->saml.public_url);
    snprintf(c->authorize_url, sizeof(c->authorize_url), "%s/saml/login", c->saml.public_url);
    snprintf(c->token_url, sizeof(c->token_url), "%s/saml/token", c->saml.public_url);
    return ERR_OK;
}

void hub_saml_free(Hub *hub) {
    if (hub->admin.saml == NULL) {
        return;
    }
    saml_keys_free(&hub->admin.saml->keys);
    crypto_wipe(hub->admin.saml, sizeof(*hub->admin.saml));
    free(hub->admin.saml);
    hub->admin.saml = NULL;
}

ErrCode hub_saml_open(Hub *hub) {
    if (hub->admin.saml == NULL) {
        return ERR_OK;
    }
    HubHttpSpec spec = {
        .host = hub->config.saml_host,
        .port = hub->config.saml_port,
        .max_conns = HUB_SAML_MAX_CONNS,
        .request_cap = HUB_SAML_REQUEST_BYTES,
        .timeout_ms = HUB_SAML_TIMEOUT_MS,
        .is_complete = hub_http_request_complete,
        .route = hub_saml_route,
    };
    ErrCode err = hub_http_open(&hub->admin.saml_http, &spec);
    if (err == ERR_OK) {
        LOG_INFO("SAML sign-in on port %u", (unsigned)hub->admin.saml_http.port);
    }
    return err;
}

uint16_t hub_saml_port(const Hub *hub) {
    return (hub != NULL && hub->admin.saml_http.fd >= 0) ? hub->admin.saml_http.port : 0u;
}

static void saml_login_clear(SamlLogin *login) {
    crypto_wipe(login, sizeof(*login));
}

static SamlLogin *saml_login_new(HubSaml *saml, int64_t now_ms) {
    SamlLogin *oldest = NULL;
    for (uint32_t i = 0; i < HUB_SAML_MAX_LOGINS; i++) {
        SamlLogin *login = &saml->logins[i];
        if (login->stage == SAML_LOGIN_FREE || login->expires_ms <= now_ms) {
            saml_login_clear(login);
            return login;
        }
        bool is_older = oldest == NULL || login->expires_ms < oldest->expires_ms;
        if (login->stage == SAML_LOGIN_AT_PROVIDER && is_older) {
            oldest = login;
        }
    }
    if (oldest != NULL) {
        saml_login_clear(oldest);
    }
    return oldest;
}

static bool saml_text_equals(const char *a, const char *b, size_t len) {
    return strlen(a) == len && strlen(b) == len &&
           crypto_bytes_equal((const uint8_t *)a, (const uint8_t *)b, len);
}

static SamlLogin *saml_login_find(HubSaml *saml, SamlLoginStage stage, const char *key) {
    int64_t now_ms = link_now_ms();
    for (uint32_t i = 0; i < HUB_SAML_MAX_LOGINS; i++) {
        SamlLogin *login = &saml->logins[i];
        if (login->stage != stage || login->expires_ms <= now_ms) {
            continue;
        }
        bool is_match = (stage == SAML_LOGIN_AT_PROVIDER) ? saml_text_equals(login->request_id, key, SAML_ID_CHARS)
                                                          : saml_text_equals(login->secret, key, SAML_SECRET_CHARS);
        if (is_match) {
            return login;
        }
    }
    return NULL;
}

static ErrCode saml_random_text(char out[SAML_SECRET_CHARS + 1]) {
    uint8_t secret[SAML_SECRET_BYTES];
    crypto_random_bytes(secret, sizeof(secret));
    ErrCode err = crypto_base64url_encode(bytes_make(secret, sizeof(secret)), out, SAML_SECRET_CHARS + 1u);
    crypto_wipe(secret, sizeof(secret));
    return err;
}

static bool saml_is_token_text(const char *text) {
    for (size_t i = 0; text[i] != '\0'; i++) {
        char c = text[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                     c == '_' || c == '.' || c == '~';
        if (!is_ok) {
            return false;
        }
    }
    return text[0] != '\0';
}

static bool saml_redirect_is_loopback(const char *uri) {
    static const char PREFIX[] = "http://127.0.0.1:";
    size_t start = sizeof(PREFIX) - 1u;
    if (strncmp(uri, PREFIX, start) != 0) {
        return false;
    }
    size_t digits = strspn(uri + start, "0123456789");
    size_t port = 0;
    return digits > 0 && digits <= 5u && hub_http_parse_size(str_make(uri + start, digits), UINT16_MAX, &port) &&
           port > 0 && strcmp(uri + start + digits, "/callback") == 0;
}

static bool saml_param_is(StrSlice query, const char *name, const char *expected) {
    char value[PROTO_MAX_SSO_URL_BYTES + 1];
    return sso_query_find(query, name, value, sizeof(value)) && strcmp(value, expected) == 0;
}

static bool saml_read_login(const Hub *hub, StrSlice query, SamlLogin *out) {
    return saml_param_is(query, "response_type", "code") &&
           saml_param_is(query, "client_id", hub->config.sso.client_id) &&
           saml_param_is(query, "code_challenge_method", "S256") &&
           sso_query_find(query, "code_challenge", out->challenge, sizeof(out->challenge)) &&
           strlen(out->challenge) == SAML_SECRET_CHARS && saml_is_token_text(out->challenge) &&
           sso_query_find(query, "state", out->client_state, sizeof(out->client_state)) &&
           saml_is_token_text(out->client_state) && sso_query_find(query, "nonce", out->nonce, sizeof(out->nonce)) &&
           saml_is_token_text(out->nonce) &&
           sso_query_find(query, "redirect_uri", out->redirect_uri, sizeof(out->redirect_uri)) &&
           saml_redirect_is_loopback(out->redirect_uri);
}

static void saml_route_login(Hub *hub, HubHttpConn *c, StrSlice query) {
    HubSaml *saml = hub->admin.saml;
    SamlLogin fresh = {0};
    if (!saml_read_login(hub, query, &fresh)) {
        hub_http_respond_text(c, 400, "Bad Request", "Start the sign-in from Clack.\n");
        return;
    }
    char random[SAML_SECRET_CHARS + 1];
    int64_t now_ms = link_now_ms();
    SamlLogin *login = saml_login_new(saml, now_ms);
    if (login == NULL || saml_random_text(random) != ERR_OK) {
        hub_http_respond_text(c, 503, "Service Unavailable", "Too many sign-ins at once. Try again in a minute.\n");
        return;
    }
    snprintf(fresh.request_id, sizeof(fresh.request_id), "_%s", random);
    fresh.stage = SAML_LOGIN_AT_PROVIDER;
    fresh.expires_ms = now_ms + HUB_SAML_LOGIN_TTL_MS;
    SamlRequest request = {
        .idp_url = hub->config.sso.saml.idp_url,
        .sp_entity_id = hub->config.sso.client_id,
        .acs_url = saml->acs_url,
        .request_id = fresh.request_id,
        .now_s = hub_wall_clock_ms() / 1000,
    };
    char url[SAML_REDIRECT_URL_BYTES];
    if (saml_request_redirect_url(&request, url, sizeof(url)) != ERR_OK) {
        hub_http_respond_text(c, 500, "Internal Server Error", "Could not build the sign-in request.\n");
        return;
    }
    *login = fresh;
    hub_http_redirect(c, url);
}

static void saml_send_to_client(HubHttpConn *c, const SamlLogin *login, const char *name, const char *value) {
    char url[512];
    snprintf(url, sizeof(url), "%s?", login->redirect_uri);
    if (sso_query_append(url, sizeof(url), name, value) &&
        sso_query_append(url, sizeof(url), "state", login->client_state)) {
        hub_http_redirect(c, url);
    } else {
        hub_http_respond_text(c, 500, "Internal Server Error", "Could not go back to Clack.\n");
    }
    crypto_wipe(url, sizeof(url));
}

static ErrCode saml_check_response(Hub *hub, StrSlice form, const char *request_id, SamlIdentity *out) {
    HubSaml *saml = hub->admin.saml;
    const char *path = hub->config.sso.saml.certificate_path;
    if (hub_sso_file_mtime(path) != saml->keys_mtime_s) {
        ErrCode load_err = saml_load_keys(saml, path);
        if (load_err != ERR_OK) {
            LOG_WARN("saml: keeping the old certificates, the file does not load: %s", err_str(load_err));
        }
    }
    SamlScratch *scratch = calloc(1, sizeof(*scratch));
    if (scratch == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t len = 0;
    const char *reason = "the SAMLResponse field is missing, too large or not base64";
    ErrCode err = ERR_MALFORMED_PACKET;
    if (sso_query_find_wrapped(form, "SAMLResponse", scratch->text, sizeof(scratch->text))) {
        err = crypto_base64_decode(str_from_cstr(scratch->text), scratch->xml, sizeof(scratch->xml), &len);
    }
    if (err == ERR_OK) {
        SamlExpect expect = {
            .idp_entity_id = hub->config.sso.issuer,
            .sp_entity_id = hub->config.sso.client_id,
            .acs_url = saml->acs_url,
            .request_id = request_id,
            .now_s = hub_wall_clock_ms() / 1000,
        };
        err = saml_response_verify(str_make((const char *)scratch->xml, len), saml->keys, &expect, out, &reason);
    }
    if (err != ERR_OK) {
        LOG_WARN("saml: sign-in refused: %s", reason);
    }
    crypto_wipe(scratch, sizeof(*scratch));
    free(scratch);
    return err;
}

static void saml_route_acs(Hub *hub, HubHttpConn *c, StrSlice form) {
    HubSaml *saml = hub->admin.saml;
    char relay[SAML_ID_CHARS + 1] = {0};
    bool has_relay = sso_query_find(form, "RelayState", relay, sizeof(relay));
    SamlLogin *login = has_relay ? saml_login_find(saml, SAML_LOGIN_AT_PROVIDER, relay) : NULL;
    if (login == NULL) {
        hub_http_respond_text(c, 400, "Bad Request",
                              "This sign-in did not start in Clack, or it has expired. Start it again from Clack.\n");
        return;
    }
    if (!rate_bucket_take(&saml->verify_bucket, &VERIFY_RATE, link_now_ms())) {
        hub_http_respond_text(c, 429, "Too Many Requests", "Too many sign-ins at once. Reload this page.\n");
        return;
    }
    ErrCode err = saml_check_response(hub, form, login->request_id, &login->identity);
    if (err == ERR_OK) {
        err = saml_random_text(login->secret);
    }
    if (err != ERR_OK) {
        saml_send_to_client(c, login, "error", "access_denied");
        saml_login_clear(login);
        return;
    }
    login->stage = SAML_LOGIN_HAS_CODE;
    login->expires_ms = link_now_ms() + HUB_SAML_CODE_TTL_MS;
    saml_send_to_client(c, login, "code", login->secret);
}

static bool saml_verifier_matches(StrSlice form, const char *challenge) {
    char verifier[129];
    char actual[SAML_SECRET_CHARS + 1];
    uint8_t digest[CRYPTO_SHA256_BYTES];
    if (!sso_query_find(form, "code_verifier", verifier, sizeof(verifier))) {
        return false;
    }
    crypto_sha256(bytes_make((const uint8_t *)verifier, strlen(verifier)), digest);
    crypto_wipe(verifier, sizeof(verifier));
    return crypto_base64url_encode(bytes_make(digest, sizeof(digest)), actual, sizeof(actual)) == ERR_OK &&
           saml_text_equals(actual, challenge, SAML_SECRET_CHARS);
}

static void saml_route_token(Hub *hub, HubHttpConn *c, StrSlice form) {
    static const char REFUSED[] = "{\"error\":\"invalid_grant\"}";
    char code[SAML_SECRET_CHARS + 1] = {0};
    bool has_code = sso_query_find(form, "code", code, sizeof(code));
    SamlLogin *login = has_code ? saml_login_find(hub->admin.saml, SAML_LOGIN_HAS_CODE, code) : NULL;
    bool is_valid = login != NULL && saml_param_is(form, "grant_type", "authorization_code") &&
                    saml_param_is(form, "client_id", hub->config.sso.client_id) &&
                    saml_param_is(form, "redirect_uri", login->redirect_uri) &&
                    saml_verifier_matches(form, login->challenge) && saml_random_text(login->secret) == ERR_OK;
    if (!is_valid) {
        if (login != NULL) {
            saml_login_clear(login);
        }
        hub_http_respond(c, 400, "Bad Request", "application/json", REFUSED, sizeof(REFUSED) - 1u);
        return;
    }
    login->stage = SAML_LOGIN_HAS_TICKET;
    login->expires_ms = link_now_ms() + HUB_SAML_CODE_TTL_MS;
    char body[128];
    int n = snprintf(body, sizeof(body), "{\"token_type\":\"N_A\",\"id_token\":\"%s\"}", login->secret);
    hub_http_respond(c, 200, "OK", "application/json", body, (size_t)n);
    crypto_wipe(body, sizeof(body));
}

static void saml_route_metadata(const Hub *hub, HubHttpConn *c) {
    char xml[SAML_METADATA_BYTES];
    if (saml_metadata_xml(hub->config.sso.client_id, hub->admin.saml->acs_url, xml, sizeof(xml)) != ERR_OK) {
        hub_http_respond_text(c, 500, "Internal Server Error", "error\n");
        return;
    }
    hub_http_respond(c, 200, "OK", "application/samlmetadata+xml", xml, strlen(xml));
}

static bool saml_line_is(StrSlice line, const char *method_and_path, StrSlice *out_query) {
    size_t len = strlen(method_and_path);
    if (line.len <= len || memcmp(line.ptr, method_and_path, len) != 0) {
        return false;
    }
    *out_query = str_make("", 0);
    if (line.ptr[len] == ' ') {
        return true;
    }
    const char *start = line.ptr + len + 1u;
    const char *space = memchr(start, ' ', line.len - len - 1u);
    if (line.ptr[len] != '?' || space == NULL) {
        return false;
    }
    *out_query = str_make(start, (size_t)(space - start));
    return true;
}

static bool saml_read_form(const HubHttpConn *c, size_t head, StrSlice *out_form) {
    size_t len = 0;
    StrSlice length = hub_http_header(str_make(c->request, head), "content-length:");
    if (!hub_http_parse_size(length, c->request_len - head, &len) || len == 0) {
        return false;
    }
    *out_form = str_make(c->request + head, len);
    return true;
}

void hub_saml_route(Hub *hub, HubHttpConn *c) {
    size_t head = hub_http_header_end(c);
    const char *line_end = memchr(c->request, '\r', c->request_len);
    if (head == 0 || line_end == NULL) {
        hub_http_respond_text(c, 400, "Bad Request", "malformed request\n");
        return;
    }
    StrSlice line = str_make(c->request, (size_t)(line_end - c->request));
    StrSlice query = {0};
    StrSlice form = {0};
    if (saml_line_is(line, "GET /saml/login", &query)) {
        saml_route_login(hub, c, query);
    } else if (saml_line_is(line, "GET /saml/metadata", &query)) {
        saml_route_metadata(hub, c);
    } else if (saml_line_is(line, "POST /saml/acs", &query) && saml_read_form(c, head, &form)) {
        saml_route_acs(hub, c, form);
    } else if (saml_line_is(line, "POST /saml/token", &query) && saml_read_form(c, head, &form)) {
        saml_route_token(hub, c, form);
    } else {
        hub_http_respond_text(c, 404, "Not Found", "not found\n");
    }
}

ErrCode hub_saml_take_ticket(Hub *hub, ByteSlice ticket, StrSlice nonce, OidcClaims *out_claims) {
    char key[SAML_SECRET_CHARS + 1] = {0};
    if (ticket.len != SAML_SECRET_CHARS || nonce.len == 0) {
        return ERR_AUTH_FAILED;
    }
    memcpy(key, ticket.ptr, ticket.len);
    SamlLogin *login = saml_login_find(hub->admin.saml, SAML_LOGIN_HAS_TICKET, key);
    crypto_wipe(key, sizeof(key));
    if (login == NULL) {
        return ERR_AUTH_FAILED;
    }
    bool is_same_nonce = strlen(login->nonce) == nonce.len &&
                         crypto_bytes_equal((const uint8_t *)login->nonce, (const uint8_t *)nonce.ptr, nonce.len);
    if (is_same_nonce) {
        snprintf(out_claims->subject, sizeof(out_claims->subject), "%s", login->identity.subject);
        snprintf(out_claims->email, sizeof(out_claims->email), "%s", login->identity.email);
        out_claims->is_email_verified = login->identity.email[0] != '\0';
    }
    saml_login_clear(login);
    return is_same_nonce ? ERR_OK : ERR_AUTH_FAILED;
}
