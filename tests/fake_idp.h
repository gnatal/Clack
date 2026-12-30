#ifndef CLACK_TESTS_FAKE_IDP_H
#define CLACK_TESTS_FAKE_IDP_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "net/http_client.h"
#include "platform/plat_net.h"
#include "test_util.h"

#define IDP_VALUE_BYTES 512u
#define IDP_CODE        "code/with+odd=chars"

typedef struct FakeIdp FakeIdp;
typedef void (*FakeIdpReplyFn)(FakeIdp *idp, char *out, size_t cap);

struct FakeIdp {
    int listen_fd;
    uint16_t port;
    pthread_t thread;
    atomic_bool should_stop;
    atomic_uint token_requests;
    FakeIdpReplyFn reply_fn;
    void *reply_ctx;
    int status;
    char client_id[IDP_VALUE_BYTES];
    char challenge[IDP_VALUE_BYTES];
    char nonce[IDP_VALUE_BYTES];
    char state[IDP_VALUE_BYTES];
    char redirect_uri[IDP_VALUE_BYTES];
};

static inline bool idp_param(const char *text, const char *name, char out[IDP_VALUE_BYTES]) {
    char needle[64];
    snprintf(needle, sizeof(needle), "%s=", name);
    const char *at = text;
    while ((at = strstr(at, needle)) != NULL && at != text && at[-1] != '&' && at[-1] != '?' && at[-1] != '\n') {
        at++;
    }
    out[0] = '\0';
    if (at == NULL) {
        return false;
    }
    at += strlen(needle);
    size_t n = 0;
    while (*at != '\0' && *at != '&' && n + 1u < IDP_VALUE_BYTES) {
        if (*at == '%' && at[1] != '\0' && at[2] != '\0') {
            char hex[3] = {at[1], at[2], '\0'};
            out[n++] = (char)strtol(hex, NULL, 16);
            at += 3;
        } else {
            out[n++] = *at++;
        }
    }
    out[n] = '\0';
    return true;
}

static inline void idp_check_form(FakeIdp *idp, const char *form) {
    char value[IDP_VALUE_BYTES];
    CHECK(idp_param(form, "grant_type", value) && strcmp(value, "authorization_code") == 0);
    CHECK(idp_param(form, "code", value) && strcmp(value, IDP_CODE) == 0);
    CHECK(idp_param(form, "client_id", value) && strcmp(value, idp->client_id) == 0);
    CHECK(idp_param(form, "redirect_uri", value) && strcmp(value, idp->redirect_uri) == 0);
    CHECK(strstr(form, "client_secret") == NULL);
    CHECK(idp_param(form, "code_verifier", value) && strlen(value) >= 43u);
    uint8_t digest[CRYPTO_SHA256_BYTES];
    char challenge[64];
    crypto_sha256(bytes_make((const uint8_t *)value, strlen(value)), digest);
    CHECK(crypto_base64url_encode(bytes_make(digest, sizeof(digest)), challenge, sizeof(challenge)) == ERR_OK);
    CHECK(strcmp(challenge, idp->challenge) == 0);
}

static inline bool idp_request_is_complete(const char *request, size_t len) {
    const char *body = strstr(request, "\r\n\r\n");
    char value[32];
    if (body == NULL) {
        return false;
    }
    size_t head = (size_t)(body - request) + 4u;
    return http_find_header(str_make(request, head), "Content-Length", value, sizeof(value)) &&
           len - head >= strtoul(value, NULL, 10);
}

static inline void idp_serve(FakeIdp *idp, int fd) {
    char request[8192] = {0};
    size_t len = 0;
    while (len + 1u < sizeof(request) && !idp_request_is_complete(request, len)) {
        ssize_t n = plat_recv(fd, request + len, sizeof(request) - 1u - len);
        if (n <= 0) {
            return;
        }
        len += (size_t)n;
        request[len] = '\0';
    }
    CHECK(strncmp(request, "POST /token HTTP/1.0\r\n", 22) == 0);
    const char *form = strstr(request, "\r\n\r\n") + 4;
    idp_check_form(idp, form);
    static char body[80000];
    static char reply[81000];
    idp->reply_fn(idp, body, sizeof(body));
    int n = snprintf(reply, sizeof(reply), "HTTP/1.1 %d X\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
                     idp->status, strlen(body), body);
    size_t sent = 0;
    while (sent < (size_t)n) {
        ssize_t part = plat_send(fd, reply + sent, (size_t)n - sent);
        if (part <= 0) {
            break;
        }
        sent += (size_t)part;
    }
    atomic_fetch_add(&idp->token_requests, 1u);
}

static inline void *idp_main(void *arg) {
    FakeIdp *idp = arg;
    while (!atomic_load(&idp->should_stop)) {
        PlatPollFd pfd = plat_pollfd(idp->listen_fd, POLLIN);
        if (plat_poll(&pfd, 1, 20) <= 0) {
            continue;
        }
        int fd = plat_accept(idp->listen_fd, NULL, NULL);
        if (fd >= 0) {
            idp_serve(idp, fd);
            plat_socket_close(fd);
        }
    }
    return NULL;
}

static inline void idp_start(FakeIdp *idp, FakeIdpReplyFn reply_fn, void *reply_ctx) {
    memset(idp, 0, sizeof(*idp));
    idp->reply_fn = reply_fn;
    idp->reply_ctx = reply_ctx;
    idp->status = 200;
    idp->listen_fd = plat_socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = (socklen_t)sizeof(addr);
    CHECK(plat_bind(idp->listen_fd, (const struct sockaddr *)&addr, len) == 0);
    CHECK(plat_listen(idp->listen_fd, 8) == 0);
    CHECK(plat_getsockname(idp->listen_fd, (struct sockaddr *)&addr, &len) == 0);
    idp->port = ntohs(addr.sin_port);
    CHECK(pthread_create(&idp->thread, NULL, idp_main, idp) == 0);
}

static inline void idp_stop(FakeIdp *idp) {
    atomic_store(&idp->should_stop, true);
    pthread_join(idp->thread, NULL);
    plat_socket_close(idp->listen_fd);
}

static inline void idp_read_browser_url(FakeIdp *idp, const char *url) {
    char value[IDP_VALUE_BYTES];
    CHECK(idp_param(url, "response_type", value) && strcmp(value, "code") == 0);
    CHECK(idp_param(url, "scope", value) && strcmp(value, "openid email profile") == 0);
    CHECK(idp_param(url, "code_challenge_method", value) && strcmp(value, "S256") == 0);
    CHECK(idp_param(url, "client_id", idp->client_id));
    CHECK(idp_param(url, "code_challenge", idp->challenge) && strlen(idp->challenge) == 43u);
    CHECK(idp_param(url, "nonce", idp->nonce) && strlen(idp->nonce) == 43u);
    CHECK(idp_param(url, "state", idp->state) && strlen(idp->state) == 43u);
    CHECK(idp_param(url, "redirect_uri", idp->redirect_uri));
    CHECK(strncmp(idp->redirect_uri, "http://127.0.0.1:", 17) == 0);
}

static inline ErrCode idp_ignore_body(void *ctx, const uint8_t *data, size_t len) {
    (void)ctx;
    (void)data;
    (void)len;
    return ERR_OK;
}

static inline ErrCode idp_browser_visit(const FakeIdp *idp, const char *query) {
    char url[UNFURL_MAX_URL_BYTES];
    snprintf(url, sizeof(url), "%s?%s", idp->redirect_uri, query);
    HttpGetOptions opts = {.max_body_bytes = 65536u, .timeout_ms = 5000u, .allow_private = true};
    return http_get(str_from_cstr(url), &opts, idp_ignore_body, NULL);
}

static inline ErrCode idp_browser_approve(const FakeIdp *idp) {
    char query[IDP_VALUE_BYTES * 2u];
    snprintf(query, sizeof(query), "code=code%%2Fwith%%2Bodd%%3Dchars&state=%s", idp->state);
    return idp_browser_visit(idp, query);
}

#endif
