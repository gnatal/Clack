#include <pthread.h>
#include <sodium.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL.h>

#include "core/i18n.h"
#include "crypto/crypto.h"
#include "fake_idp.h"
#ifdef CLACK_HAVE_SAML
#include "fake_saml_idp.h"
#endif
#include "hub/hub.h"
#include "test_tmpdir.h"
#include "test_util.h"
#include "ui/app/app_internal.h"

#define ISSUER  "https://idp.example.com"
#define CLIENT  "clack-desktop"
#define WAIT_MS 10000u

typedef struct {
    uint8_t secret[crypto_sign_SECRETKEYBYTES];
    const char *subject;
    const char *email;
} IdpUser;

typedef struct {
    Hub *hub;
    pthread_t thread;
    char dir[TEST_TMP_PATH_BYTES];
} LiveHub;

typedef struct {
    AppState *state;
    FakeIdp *idp;
    uint32_t browser_opens;
    bool should_approve;
#ifdef CLACK_HAVE_SAML
    FakeSamlIdp *saml;
#endif
} Client;

static void encode(const void *data, size_t len, char *out, size_t cap) {
    CHECK(crypto_base64url_encode(bytes_make(data, len), out, cap) == ERR_OK);
}

static void reply_signed_token(FakeIdp *idp, char *out, size_t cap) {
    static const char HEADER[] = "{\"alg\":\"EdDSA\",\"kid\":\"k1\"}";
    const IdpUser *user = idp->reply_ctx;
    long long now = (long long)time(NULL);
    char claims[1024];
    snprintf(claims, sizeof(claims),
             "{\"iss\":\"%s\",\"sub\":\"%s\",\"aud\":\"%s\",\"nonce\":\"%s\",\"iat\":%lld,\"exp\":%lld,"
             "\"email\":\"%s\",\"email_verified\":true}",
             ISSUER, user->subject, CLIENT, idp->nonce, now, now + 300, user->email);
    char header64[128];
    char claims64[1500];
    char signed_part[1700];
    encode(HEADER, strlen(HEADER), header64, sizeof(header64));
    encode(claims, strlen(claims), claims64, sizeof(claims64));
    int n = snprintf(signed_part, sizeof(signed_part), "%s.%s", header64, claims64);
    CHECK(n > 0 && (size_t)n < sizeof(signed_part));
    uint8_t sig[crypto_sign_BYTES];
    char sig64[128];
    crypto_sign_detached(sig, NULL, (const uint8_t *)signed_part, (size_t)n, user->secret);
    encode(sig, sizeof(sig), sig64, sizeof(sig64));
    snprintf(out, cap, "{\"access_token\":\"x\",\"id_token\":\"%s.%s\"}", signed_part, sig64);
}

static void write_jwks(const char *path, const uint8_t public_key[crypto_sign_PUBLICKEYBYTES]) {
    char x[64];
    encode(public_key, crypto_sign_PUBLICKEYBYTES, x, sizeof(x));
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f != NULL) {
        fprintf(f, "{\"keys\":[{\"kty\":\"OKP\",\"crv\":\"Ed25519\",\"kid\":\"k1\",\"x\":\"%s\"}]}", x);
        fclose(f);
    }
}

#ifdef CLACK_HAVE_SAML
static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f != NULL) {
        fputs(text, f);
        fclose(f);
    }
}
#endif

static void *hub_main(void *arg) {
    (void)hub_run(arg);
    return NULL;
}

static void hub_start(LiveHub *lh, const HubConfig *cfg) {
    CHECK(hub_create(cfg, &lh->hub) == ERR_OK);
    if (lh->hub == NULL) {
        exit(1);
    }
    CHECK(pthread_create(&lh->thread, NULL, hub_main, lh->hub) == 0);
}

static void hub_open(LiveHub *lh, const uint8_t *public_key, uint16_t idp_port, const HubSsoConfig *saml,
                     uint16_t saml_port) {
    CHECK(test_tmp_make_dir("sso-hub", lh->dir));
    char db[TEST_TMP_PATH_BYTES + 32];
    char blobs[TEST_TMP_PATH_BYTES + 32];
    char segments[TEST_TMP_PATH_BYTES + 32];
    snprintf(db, sizeof(db), "%s/server.db", lh->dir);
    snprintf(blobs, sizeof(blobs), "%s/blobs", lh->dir);
    snprintf(segments, sizeof(segments), "%s/segments", lh->dir);
    HubConfig cfg = {.is_loopback_only = true, .db_path = db, .blob_dir = blobs, .seg_dir = segments};
    cfg.live.user_rate = (RateLimit){.burst = 400u, .per_second = 400u};
    cfg.password_cost = AUTH_COST_MIN;
    if (public_key != NULL) {
        HubSsoConfig *sso = &cfg.sso;
        sso->is_enabled = true;
        sso->auto_provision = true;
        sso->disable_passwords = true;
        snprintf(sso->issuer, sizeof(sso->issuer), "%s", ISSUER);
        snprintf(sso->client_id, sizeof(sso->client_id), "%s", CLIENT);
        snprintf(sso->authorize_url, sizeof(sso->authorize_url), "https://idp.example.com/authorize");
        snprintf(sso->token_url, sizeof(sso->token_url), "http://127.0.0.1:%u/token", (unsigned)idp_port);
        snprintf(sso->allowed_domains[0], sizeof(sso->allowed_domains[0]), "example.com");
        sso->allowed_domain_count = 1u;
        int n = snprintf(sso->jwks_path, sizeof(sso->jwks_path), "%s/jwks.json", lh->dir);
        CHECK(n > 0 && (size_t)n < sizeof(sso->jwks_path));
        write_jwks(sso->jwks_path, public_key);
    } else if (saml != NULL) {
        cfg.sso = *saml;
        cfg.saml_port = saml_port;
    }
    hub_start(lh, &cfg);
}

static void hub_close(LiveHub *lh) {
    hub_request_stop(lh->hub);
    pthread_join(lh->thread, NULL);
    hub_destroy(&lh->hub);
    test_tmp_remove_dir(lh->dir);
}

static void on_open_url(StrSlice url, void *userdata) {
    Client *client = userdata;
    client->browser_opens++;
#ifdef CLACK_HAVE_SAML
    if (client->saml != NULL) {
        saml_idp_browse(client->saml, url.ptr);
        return;
    }
#endif
    CHECK(client->state->transport == NULL);
    CHECK(app_auth_is_busy(client->state));
    CHECK(url.len > 34u && memcmp(url.ptr, "https://idp.example.com/authorize?", 34) == 0);
    idp_read_browser_url(client->idp, url.ptr);
    CHECK(strcmp(client->idp->client_id, CLIENT) == 0);
    if (client->should_approve) {
        CHECK(idp_browser_approve(client->idp) == ERR_OK);
    }
}

static void type_field(AppState *state, uint32_t field, const char *text) {
    input_edit_clear(&state->modal_inputs[field]);
    input_edit_insert(&state->modal_inputs[field], str_from_cstr(text));
}

static void submit(Client *client, const Hub *hub, AuthMode mode, const char *name) {
    char server[64];
    snprintf(server, sizeof(server), "127.0.0.1:%u", (unsigned)hub_port(hub));
    app_auth_set_mode(client->state, mode);
    CHECK(client->state->auth_mode == mode);
    type_field(client->state, 0, server);
    type_field(client->state, 1, name);
    if (mode == AUTH_MODE_SIGN_IN) {
        type_field(client->state, 2, "some-password");
    }
    app_auth_submit(client->state);
    client->state->on_open_url = on_open_url;
    client->state->on_open_url_userdata = client;
}

static void pump_until_idle(Client *client) {
    uint64_t deadline = SDL_GetTicks() + WAIT_MS;
    do {
        app_drain_events(client->state);
        client->state->on_open_url = on_open_url;
        client->state->on_open_url_userdata = client;
        SDL_Delay(2);
    } while (SDL_GetTicks() < deadline && app_auth_is_busy(client->state));
    CHECK(!app_auth_is_busy(client->state));
}

static void client_open(Client *client, SDL_Renderer *renderer, FakeIdp *idp, const char *dir) {
    AppConfig config = {0};
    snprintf(config.data_dir, sizeof(config.data_dir), "%s/", dir);
    client->state = calloc(1, sizeof(*client->state));
    if (client->state == NULL) {
        exit(1);
    }
    client->idp = idp;
    client->should_approve = true;
    CHECK(app_init(client->state, &config, renderer, NULL, NULL) == ERR_OK);
}

static void client_close(Client *client) {
    app_shutdown(client->state);
    free(client->state);
    client->state = NULL;
}

static void check_first_sign_in(Client *client, const Hub *hub) {
    submit(client, hub, AUTH_MODE_SIGN_IN, "ana");
    pump_until_idle(client);
    CHECK(client->state->conn_status == CONN_STATUS_SIGNED_OUT);
    CHECK(client->state->auth_mode == AUTH_MODE_SSO);
    CHECK(strcmp(client->state->modal_error, TR("This server only accepts single sign-on.")) == 0);
    CHECK(client->browser_opens == 0u);

    submit(client, hub, AUTH_MODE_SSO, "ana");
    pump_until_idle(client);
    CHECK(client->browser_opens == 1u);
    CHECK(client->state->conn_status == CONN_STATUS_ONLINE);
    CHECK(client->state->modal == MODAL_NONE);
    CHECK(client->state->account.has_memory_token);
    CHECK(client->state->self_user_id != 0);
}

static void check_refusals(Client *client, const Hub *hub, IdpUser *user) {
    submit(client, hub, AUTH_MODE_SSO, "somebody");
    pump_until_idle(client);
    CHECK(client->state->conn_status == CONN_STATUS_SIGNED_OUT);
    CHECK(strcmp(client->state->modal_error,
                 TR("Your organization's account has another user name on this server. Enter that one.")) == 0);
    CHECK(!client->state->has_account);

    user->subject = "sub-outsider";
    user->email = "eve@elsewhere.test";
    submit(client, hub, AUTH_MODE_SSO, "eve");
    pump_until_idle(client);
    CHECK(client->state->conn_status == CONN_STATUS_SIGNED_OUT);
    CHECK(strcmp(client->state->modal_error,
                 TR("Your organization's account may not sign in to this server: ask your workspace admin.")) == 0);
}

static void check_cancel(Client *client, const Hub *hub) {
    client->should_approve = false;
    client->browser_opens = 0;
    submit(client, hub, AUTH_MODE_SSO, "bia");
    uint64_t deadline = SDL_GetTicks() + WAIT_MS;
    while (client->browser_opens == 0u && SDL_GetTicks() < deadline) {
        app_drain_events(client->state);
        client->state->on_open_url = on_open_url;
        client->state->on_open_url_userdata = client;
        SDL_Delay(2);
    }
    CHECK(client->browser_opens == 1u);
    CHECK(app_auth_is_busy(client->state));
    app_auth_submit(client->state);
    CHECK(!app_auth_is_busy(client->state));
    CHECK(client->state->account.sso_flow == NULL);
    CHECK(client->state->auth_mode == AUTH_MODE_SSO);
    CHECK(client->state->modal_error[0] == '\0');
}

static void test_hub_with_sso(SDL_Renderer *renderer) {
    uint8_t public_key[crypto_sign_PUBLICKEYBYTES];
    IdpUser user = {.subject = "sub-ana", .email = "ana@example.com"};
    crypto_sign_keypair(public_key, user.secret);
    FakeIdp idp;
    idp_start(&idp, reply_signed_token, &user);
    LiveHub lh = {0};
    hub_open(&lh, public_key, idp.port, NULL, 0);
    char first_dir[TEST_TMP_PATH_BYTES];
    char second_dir[TEST_TMP_PATH_BYTES];
    CHECK(test_tmp_make_dir("sso-a", first_dir) && test_tmp_make_dir("sso-b", second_dir));

    Client first = {0};
    client_open(&first, renderer, &idp, first_dir);
    check_first_sign_in(&first, lh.hub);
    client_close(&first);

    Client second = {0};
    client_open(&second, renderer, &idp, second_dir);
    check_refusals(&second, lh.hub, &user);
    check_cancel(&second, lh.hub);
    client_close(&second);

    hub_close(&lh);
    idp_stop(&idp);
    test_tmp_remove_dir(first_dir);
    test_tmp_remove_dir(second_dir);
}

static void test_hub_without_sso(SDL_Renderer *renderer) {
    LiveHub lh = {0};
    hub_open(&lh, NULL, 0, NULL, 0);
    char dir[TEST_TMP_PATH_BYTES];
    CHECK(test_tmp_make_dir("sso-c", dir));
    Client client = {0};
    client_open(&client, renderer, NULL, dir);
    submit(&client, lh.hub, AUTH_MODE_SSO, "ana");
    pump_until_idle(&client);
    CHECK(client.browser_opens == 0u);
    CHECK(client.state->conn_status == CONN_STATUS_SIGNED_OUT);
    CHECK(strcmp(client.state->modal_error, TR("This server does not offer single sign-on.")) == 0);
    client_close(&client);
    hub_close(&lh);
    test_tmp_remove_dir(dir);
}

#ifdef CLACK_HAVE_SAML
static void check_saml_refusals_before_account(Client *client, const Hub *hub, FakeSamlIdp *idp,
                                               const SamlSigner *stranger) {
    SamlSigner own = idp->signer;
    idp->signer = *stranger;
    submit(client, hub, AUTH_MODE_SSO, "ana");
    pump_until_idle(client);
    CHECK(client->state->conn_status == CONN_STATUS_SIGNED_OUT);
    CHECK(strcmp(client->state->modal_error, TR("The sign-in was refused in the browser.")) == 0);
    idp->signer = own;
}

static void check_saml_refusals(Client *client, const Hub *hub, FakeSamlIdp *idp) {
    idp->doc.subject = "sub-outsider";
    idp->doc.email = "eve@elsewhere.test";
    submit(client, hub, AUTH_MODE_SSO, "eve");
    pump_until_idle(client);
    CHECK(client->state->conn_status == CONN_STATUS_SIGNED_OUT);
    CHECK(strcmp(client->state->modal_error,
                 TR("Your organization's account may not sign in to this server: ask your workspace admin.")) == 0);

    idp->doc.email = "ana@example.com";
    idp->doc.subject = "sub-ana";
    submit(client, hub, AUTH_MODE_SSO, "somebody");
    pump_until_idle(client);
    CHECK(strcmp(client->state->modal_error,
                 TR("Your organization's account has another user name on this server. Enter that one.")) == 0);

    idp->doc.sign_assertion = false;
    submit(client, hub, AUTH_MODE_SSO, "ana");
    pump_until_idle(client);
    CHECK(client->state->conn_status == CONN_STATUS_SIGNED_OUT);
    CHECK(strcmp(client->state->modal_error, TR("The sign-in was refused in the browser.")) == 0);
    CHECK(client->browser_opens == 3u);
}

static void check_saml_endpoints(const FakeSamlIdp *idp) {
    static const char LOGIN[] = "/saml/login?response_type=code&client_id=https%3A%2F%2Fchat.example.com%2Fsaml"
                                "&code_challenge_method=S256&code_challenge=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
                                "&state=st&nonce=nn&redirect_uri=";
    static const char *const redirects[] = {
        "http%3A%2F%2F127.0.0.1%3A5555%2Fcallback",      "https%3A%2F%2Fevil.example.com%2Fcallback",
        "http%3A%2F%2F127.0.0.1%3A5555%2Fcallback%2F..", "http%3A%2F%2F127.0.0.1.evil.example%2Fcallback",
        "http%3A%2F%2F127.0.0.1%3A99999%2Fcallback",     "http%3A%2F%2F127.0.0.1%3A%2Fcallback",
        "http%3A%2F%2F127.0.0.1%3A5555%40evil.example%2Fcallback"};
    char target[1024];
    char reply[SAML_IDP_REPLY_BYTES];
    for (size_t i = 0; i < sizeof(redirects) / sizeof(redirects[0]); i++) {
        snprintf(target, sizeof(target), "%s%s", LOGIN, redirects[i]);
        CHECK(saml_idp_request(idp->sp_port, "GET", target, "", reply) == ((i == 0) ? 303 : 400));
    }
    CHECK(saml_idp_request(idp->sp_port, "GET", "/saml/metadata", "", reply) == 200);
    CHECK(strstr(reply, "/saml/acs") != NULL);
    CHECK(saml_idp_request(idp->sp_port, "POST", "/saml/acs", "RelayState=_x&SAMLResponse=PGE%2BPC9hPg%3D%3D", reply) ==
          400);
    CHECK(saml_idp_request(idp->sp_port, "POST", "/saml/token", "grant_type=authorization_code&code=x", reply) == 400);
    CHECK(saml_idp_request(idp->sp_port, "GET", "/saml/acs", "", reply) == 404);
    CHECK(saml_idp_request(idp->sp_port, "GET", "/metrics", "", reply) == 404);
    CHECK(saml_idp_request(idp->sp_port, "GET", "/saml/loginx?", "", reply) == 404);
}

static void check_bad_saml_config(const HubSsoConfig *good) {
    char dir[TEST_TMP_PATH_BYTES];
    CHECK(test_tmp_make_dir("saml-bad", dir));
    for (int i = 0; i < 5; i++) {
        HubConfig cfg = {.is_loopback_only = true, .db_path = ":memory:", .blob_dir = dir};
        cfg.live.user_rate = (RateLimit){.burst = 400u, .per_second = 400u};
        cfg.sso = *good;
        switch (i) {
        case 0: cfg.sso.issuer[0] = '\0'; break;
        case 1: snprintf(cfg.sso.saml.idp_url, sizeof(cfg.sso.saml.idp_url), "http://idp.example.com/sso"); break;
        case 2: snprintf(cfg.sso.saml.public_url, sizeof(cfg.sso.saml.public_url), "http://chat.example.com"); break;
        case 3: snprintf(cfg.sso.saml.certificate_path, sizeof(cfg.sso.saml.certificate_path), "%s/none", dir); break;
        default: cfg.sso.client_id[0] = '\0'; break;
        }
        Hub *hub = NULL;
        CHECK(hub_create(&cfg, &hub) == ERR_CONFIG);
        CHECK(hub == NULL);
        hub_destroy(&hub);
    }
    test_tmp_remove_dir(dir);
}

static void test_hub_with_saml(SDL_Renderer *renderer) {
    char dir[TEST_TMP_PATH_BYTES];
    CHECK(test_tmp_make_dir("saml", dir));
    FakeSamlIdp idp;
    saml_idp_open(&idp);
    SamlSigner stranger = {0};
    signer_open(&stranger, EVP_RSA_gen(2048));
    HubSsoConfig sso = {.is_enabled = true, .auto_provision = true, .protocol = HUB_SSO_SAML,
                        .allowed_domains = {"example.com"}, .allowed_domain_count = 1u};
    snprintf(sso.issuer, sizeof(sso.issuer), "%s", idp.doc.idp);
    snprintf(sso.client_id, sizeof(sso.client_id), "%s", idp.doc.audience);
    snprintf(sso.saml.idp_url, sizeof(sso.saml.idp_url), "https://idp.example.com/sso");
    snprintf(sso.saml.public_url, sizeof(sso.saml.public_url), "http://127.0.0.1:%u", (unsigned)idp.sp_port);
    int n = snprintf(sso.saml.certificate_path, sizeof(sso.saml.certificate_path), "%s/idp.pem", dir);
    CHECK(n > 0 && (size_t)n < sizeof(sso.saml.certificate_path));
    write_text(sso.saml.certificate_path, idp.signer.pem);
    check_bad_saml_config(&sso);
    LiveHub lh = {0};
    hub_open(&lh, NULL, 0, &sso, idp.sp_port);
    CHECK(hub_saml_port(lh.hub) == idp.sp_port);
    check_saml_endpoints(&idp);

    Client client = {.saml = &idp};
    client_open(&client, renderer, NULL, dir);
    client.saml = &idp;
    check_saml_refusals_before_account(&client, lh.hub, &idp, &stranger);
    submit(&client, lh.hub, AUTH_MODE_SSO, "ana");
    pump_until_idle(&client);
    CHECK(client.state->conn_status == CONN_STATUS_ONLINE);
    CHECK(client.state->self_user_id != 0);
    client_close(&client);

    char second_dir[TEST_TMP_PATH_BYTES];
    CHECK(test_tmp_make_dir("saml-b", second_dir));
    Client second = {.saml = &idp};
    client_open(&second, renderer, NULL, second_dir);
    check_saml_refusals(&second, lh.hub, &idp);
    client_close(&second);

    hub_close(&lh);
    signer_close(&stranger);
    signer_close(&idp.signer);
    test_tmp_remove_dir(second_dir);
    test_tmp_remove_dir(dir);
}
#endif

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    CHECK(plat_net_init() == ERR_OK);
    SDL_Surface *surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer *renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer != NULL);
    if (renderer != NULL) {
        test_hub_with_sso(renderer);
        test_hub_without_sso(renderer);
#ifdef CLACK_HAVE_SAML
        test_hub_with_saml(renderer);
#endif
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return test_finish("sso_sign_in");
}
