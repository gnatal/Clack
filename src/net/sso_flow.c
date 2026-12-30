#include "net/sso_flow.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/json.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "net/http_client.h"
#include "net/sso_callback.h"
#include "platform/plat_net.h"

#define SSO_SECRET_BYTES     32u
#define SSO_SECRET_CHARS     43u
#define SSO_MAX_REPLY_BYTES  65536u
#define SSO_MAX_FORM_BYTES   8192u
#define SSO_REPLY_TOKENS     256u
#define SSO_REDIRECT_BYTES   48u

struct SsoFlow {
    pthread_mutex_t lock;
    uint32_t ref_count;
    bool is_cancelled;
    bool is_done;
    SsoFlowWakeFn wake_fn;
    void *wake_ctx;
    SsoFlowConfig config;
    int listen_fd;
    int wake_read_fd;
    int wake_write_fd;
    char redirect_uri[SSO_REDIRECT_BYTES];
    char state[SSO_SECRET_CHARS + 1];
    char verifier[SSO_SECRET_CHARS + 1];
    char browser_url[SSO_MAX_BROWSER_URL_BYTES];
    SsoFlowResult result;
};

typedef struct {
    char bytes[SSO_MAX_REPLY_BYTES + 1];
    size_t len;
    JsonToken tokens[SSO_REPLY_TOKENS];
} SsoReply;

static void sso_flow_free(SsoFlow *flow) {
    plat_socket_close(flow->listen_fd);
    plat_wake_close(&flow->wake_read_fd, &flow->wake_write_fd);
    pthread_mutex_destroy(&flow->lock);
    crypto_wipe(flow, sizeof(*flow));
    free(flow);
}

static void sso_flow_release(SsoFlow *flow) {
    pthread_mutex_lock(&flow->lock);
    flow->ref_count--;
    bool is_last = flow->ref_count == 0;
    pthread_mutex_unlock(&flow->lock);
    if (is_last) {
        sso_flow_free(flow);
    }
}

static bool sso_url_is_allowed(const char *url) {
    UnfurlParsedUrl parsed = {0};
    if (strchr(url, '#') != NULL || !unfurl_parse_url(str_from_cstr(url), &parsed)) {
        return false;
    }
    bool is_loopback = strcmp(parsed.host, "127.0.0.1") == 0 || strcmp(parsed.host, "localhost") == 0 ||
                       strcmp(parsed.host, "::1") == 0;
    return parsed.is_https || is_loopback;
}

static bool sso_config_is_valid(const SsoFlowConfig *c) {
    return c != NULL && memchr(c->authorize_url, '\0', sizeof(c->authorize_url)) != NULL &&
           memchr(c->token_url, '\0', sizeof(c->token_url)) != NULL &&
           memchr(c->client_id, '\0', sizeof(c->client_id)) != NULL && c->client_id[0] != '\0' &&
           sso_url_is_allowed(c->authorize_url) && sso_url_is_allowed(c->token_url);
}

static ErrCode sso_random_text(char out[SSO_SECRET_CHARS + 1]) {
    uint8_t secret[SSO_SECRET_BYTES];
    crypto_random_bytes(secret, sizeof(secret));
    ErrCode err = crypto_base64url_encode(bytes_make(secret, sizeof(secret)), out, SSO_SECRET_CHARS + 1u);
    crypto_wipe(secret, sizeof(secret));
    return err;
}

static ErrCode sso_make_secrets(SsoFlow *flow, char challenge[SSO_SECRET_CHARS + 1]) {
    ErrCode err = sso_random_text(flow->state);
    if (err == ERR_OK) {
        err = sso_random_text(flow->result.nonce);
    }
    if (err == ERR_OK) {
        err = sso_random_text(flow->verifier);
    }
    if (err != ERR_OK) {
        return err;
    }
    uint8_t digest[CRYPTO_SHA256_BYTES];
    crypto_sha256(bytes_make((const uint8_t *)flow->verifier, strlen(flow->verifier)), digest);
    return crypto_base64url_encode(bytes_make(digest, sizeof(digest)), challenge, SSO_SECRET_CHARS + 1u);
}

static ErrCode sso_build_browser_url(SsoFlow *flow, const char *challenge) {
    char *url = flow->browser_url;
    size_t cap = sizeof(flow->browser_url);
    bool has_query = strchr(flow->config.authorize_url, '?') != NULL;
    snprintf(url, cap, "%s%s", flow->config.authorize_url, has_query ? "" : "?");
    bool is_built = sso_query_append(url, cap, "response_type", "code") &&
                    sso_query_append(url, cap, "client_id", flow->config.client_id) &&
                    sso_query_append(url, cap, "redirect_uri", flow->redirect_uri) &&
                    sso_query_append(url, cap, "scope", "openid email profile") &&
                    sso_query_append(url, cap, "state", flow->state) &&
                    sso_query_append(url, cap, "nonce", flow->result.nonce) &&
                    sso_query_append(url, cap, "code_challenge", challenge) &&
                    sso_query_append(url, cap, "code_challenge_method", "S256");
    return is_built ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

static ErrCode sso_flow_prepare(SsoFlow *flow) {
    uint16_t port = 0;
    char challenge[SSO_SECRET_CHARS + 1] = {0};
    ErrCode err = plat_wake_open(&flow->wake_read_fd, &flow->wake_write_fd);
    if (err == ERR_OK) {
        err = sso_listener_open(&flow->listen_fd, &port);
    }
    if (err == ERR_OK) {
        err = sso_make_secrets(flow, challenge);
    }
    if (err != ERR_OK) {
        return err;
    }
    snprintf(flow->redirect_uri, sizeof(flow->redirect_uri), "http://127.0.0.1:%u/callback", (unsigned)port);
    return sso_build_browser_url(flow, challenge);
}

static ErrCode sso_reply_sink(void *ctx, const uint8_t *data, size_t len) {
    SsoReply *reply = ctx;
    if (len > SSO_MAX_REPLY_BYTES - reply->len) {
        return ERR_TOO_LARGE;
    }
    memcpy(reply->bytes + reply->len, data, len);
    reply->len += len;
    return ERR_OK;
}

static ErrCode sso_read_id_token(SsoReply *reply, SsoFlowResult *out) {
    size_t count = 0;
    ErrCode err = json_parse(reply->bytes, reply->len, reply->tokens, SSO_REPLY_TOKENS, &count);
    if (err != ERR_OK || count == 0 || reply->tokens[0].type != JSON_OBJECT) {
        return ERR_MALFORMED_PACKET;
    }
    int32_t at = json_object_find(reply->bytes, reply->tokens, count, 0, "id_token");
    if (at < 0 || reply->tokens[at].type != JSON_STRING) {
        return ERR_NOT_FOUND;
    }
    err = json_string_decode(reply->bytes, &reply->tokens[at], out->id_token, sizeof(out->id_token),
                             &out->id_token_len);
    if (err != ERR_OK) {
        return ERR_TOO_LARGE;
    }
    return (out->id_token_len > 0) ? ERR_OK : ERR_NOT_FOUND;
}

static ErrCode sso_exchange_code(SsoFlow *flow, const char *code) {
    SsoReply *reply = calloc(1, sizeof(*reply));
    char *form = calloc(1, SSO_MAX_FORM_BYTES);
    ErrCode err = ERR_OUT_OF_MEMORY;
    if (reply == NULL || form == NULL) {
        goto cleanup;
    }
    bool is_built = sso_query_append(form, SSO_MAX_FORM_BYTES, "grant_type", "authorization_code") &&
                    sso_query_append(form, SSO_MAX_FORM_BYTES, "code", code) &&
                    sso_query_append(form, SSO_MAX_FORM_BYTES, "redirect_uri", flow->redirect_uri) &&
                    sso_query_append(form, SSO_MAX_FORM_BYTES, "client_id", flow->config.client_id) &&
                    sso_query_append(form, SSO_MAX_FORM_BYTES, "code_verifier", flow->verifier);
    if (!is_built) {
        err = ERR_TOO_LARGE;
        goto cleanup;
    }
    HttpGetOptions opts = {.max_body_bytes = SSO_MAX_REPLY_BYTES,
                           .timeout_ms = SSO_TOKEN_TIMEOUT_MS,
                           .allow_private = true,
                           .accept = "application/json"};
    err = http_post_form(str_from_cstr(flow->config.token_url), str_from_cstr(form), &opts, sso_reply_sink, reply);
    if (err == ERR_OK) {
        err = sso_read_id_token(reply, &flow->result);
    }

cleanup:
    crypto_wipe(form, (form != NULL) ? SSO_MAX_FORM_BYTES : 0u);
    crypto_wipe(reply, (reply != NULL) ? sizeof(*reply) : 0u);
    free(form);
    free(reply);
    return err;
}

static void sso_flow_finish(SsoFlow *flow, ErrCode status) {
    pthread_mutex_lock(&flow->lock);
    flow->result.status = status;
    flow->is_done = true;
    if (!flow->is_cancelled && flow->wake_fn != NULL) {
        flow->wake_fn(flow->wake_ctx);
    }
    pthread_mutex_unlock(&flow->lock);
}

static void *sso_flow_main(void *arg) {
    SsoFlow *flow = arg;
    char code[SSO_MAX_CODE_BYTES + 1] = {0};
    uint64_t deadline_ms = http_now_ms() + flow->config.browser_timeout_ms;
    ErrCode err = sso_listener_wait(flow->listen_fd, flow->wake_read_fd, deadline_ms, flow->state, code);
    if (err == ERR_OK) {
        err = sso_exchange_code(flow, code);
        if (err != ERR_OK) {
            LOG_WARN("sso: the token request failed: %s", err_str(err));
        }
    }
    crypto_wipe(code, sizeof(code));
    sso_flow_finish(flow, err);
    sso_flow_release(flow);
    return NULL;
}

ErrCode sso_flow_start(const SsoFlowConfig *config, SsoFlowWakeFn wake_fn, void *wake_ctx, SsoFlow **out_flow) {
    if (out_flow == NULL || !sso_config_is_valid(config)) {
        return ERR_INVALID_ARG;
    }
    SsoFlow *flow = calloc(1, sizeof(*flow));
    if (flow == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (pthread_mutex_init(&flow->lock, NULL) != 0) {
        free(flow);
        return ERR_THREAD;
    }
    flow->ref_count = 1;
    flow->listen_fd = -1;
    flow->wake_read_fd = -1;
    flow->wake_write_fd = -1;
    flow->wake_fn = wake_fn;
    flow->wake_ctx = wake_ctx;
    flow->config = *config;
    if (flow->config.browser_timeout_ms == 0) {
        flow->config.browser_timeout_ms = SSO_BROWSER_TIMEOUT_MS;
    }
    ErrCode err = sso_flow_prepare(flow);
    if (err != ERR_OK) {
        sso_flow_free(flow);
        return err;
    }
    pthread_t thread;
    flow->ref_count = 2;
    if (pthread_create(&thread, NULL, sso_flow_main, flow) != 0) {
        sso_flow_free(flow);
        return ERR_THREAD;
    }
    pthread_detach(thread);
    *out_flow = flow;
    return ERR_OK;
}

const char *sso_flow_browser_url(const SsoFlow *flow) {
    return flow->browser_url;
}

bool sso_flow_poll(SsoFlow *flow, SsoFlowResult *out_result) {
    if (flow == NULL || out_result == NULL) {
        return false;
    }
    pthread_mutex_lock(&flow->lock);
    bool is_done = flow->is_done;
    if (is_done) {
        *out_result = flow->result;
    }
    pthread_mutex_unlock(&flow->lock);
    return is_done;
}

void sso_flow_stop(SsoFlow **flow) {
    if (flow == NULL || *flow == NULL) {
        return;
    }
    SsoFlow *f = *flow;
    *flow = NULL;
    pthread_mutex_lock(&f->lock);
    f->is_cancelled = true;
    pthread_mutex_unlock(&f->lock);
    plat_wake_signal(f->wake_write_fd);
    sso_flow_release(f);
}
