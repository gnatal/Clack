#include "net/http_client.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef CLACK_HAVE_OPENSSL
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

#include "crypto/crypto.h"
#include "net/tls.h"
#include "platform/plat_net.h"

struct HttpConn {
    int fd;
#ifdef CLACK_HAVE_OPENSSL
    SSL_CTX *ssl_ctx;
    SSL *ssl;
#endif
};

uint64_t http_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static int http_remaining_ms(uint64_t deadline_ms) {
    uint64_t now = http_now_ms();
    if (now >= deadline_ms) {
        return 0;
    }
    uint64_t diff = deadline_ms - now;
    return (diff > 60000u) ? 60000 : (int)diff;
}

static bool http_wait_fd(int fd, short events, uint64_t deadline_ms) {
    int rem = http_remaining_ms(deadline_ms);
    if (rem <= 0) {
        return false;
    }
    PlatPollFd pfd = plat_pollfd(fd, events);
    return plat_poll(&pfd, 1, rem) > 0;
}

static int http_try_connect(const struct addrinfo *ai, uint64_t deadline_ms) {
    int s = plat_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (s < 0) {
        return -1;
    }
    (void)plat_socket_set_nonblocking(s);
    if (plat_connect(s, ai->ai_addr, (socklen_t)ai->ai_addrlen) == 0) {
        return s;
    }
    if (errno == EINPROGRESS && http_wait_fd(s, POLLOUT, deadline_ms)) {
        int so_err = 0;
        if (plat_getsockopt_int(s, SOL_SOCKET, SO_ERROR, &so_err) && so_err == 0) {
            return s;
        }
    }
    plat_socket_close(s);
    return -1;
}

static ErrCode http_connect(const UnfurlParsedUrl *url, bool allow_private, uint64_t deadline_ms, int *out_fd) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)url->port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    struct addrinfo *res = NULL;
    if (getaddrinfo(url->host, port_str, &hints, &res) != 0 || res == NULL) {
        return ERR_IO;
    }
    ErrCode err = ERR_IO;
    bool saw_refused = false;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        if (!allow_private && !unfurl_sockaddr_is_public(ai->ai_addr)) {
            saw_refused = true;
            continue;
        }
        if (http_remaining_ms(deadline_ms) <= 0) {
            err = ERR_TIMEOUT;
            break;
        }
        int fd = http_try_connect(ai, deadline_ms);
        if (fd >= 0) {
            *out_fd = fd;
            err = ERR_OK;
            break;
        }
    }
    freeaddrinfo(res);
    if (err == ERR_IO && saw_refused) {
        err = ERR_FORBIDDEN;
    }
    return err;
}

#ifdef CLACK_HAVE_OPENSSL
static ErrCode http_tls_handshake(HttpConn *c, const char *host, uint64_t deadline_ms) {
    c->ssl_ctx = SSL_CTX_new(TLS_client_method());
    if (c->ssl_ctx == NULL) {
        return ERR_IO;
    }
    tls_use_system_roots(c->ssl_ctx);
    SSL_CTX_set_min_proto_version(c->ssl_ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(c->ssl_ctx, SSL_VERIFY_PEER, NULL);
    c->ssl = SSL_new(c->ssl_ctx);
    if (c->ssl == NULL) {
        return ERR_IO;
    }
    (void)SSL_set_tlsext_host_name(c->ssl, host);
    X509_VERIFY_PARAM *vparam = SSL_get0_param(c->ssl);
    if (vparam != NULL) {
        (void)X509_VERIFY_PARAM_set1_host(vparam, host, 0);
    }
    SSL_set_fd(c->ssl, c->fd);
    for (;;) {
        int rc = SSL_connect(c->ssl);
        if (rc == 1) {
            return ERR_OK;
        }
        int ssl_err = SSL_get_error(c->ssl, rc);
        if (ssl_err == SSL_ERROR_WANT_READ && http_wait_fd(c->fd, POLLIN, deadline_ms)) {
            continue;
        }
        if (ssl_err == SSL_ERROR_WANT_WRITE && http_wait_fd(c->fd, POLLOUT, deadline_ms)) {
            continue;
        }
        return ERR_CRYPTO;
    }
}
#endif

ErrCode http_conn_open(const UnfurlParsedUrl *url, bool allow_private, uint64_t deadline_ms, HttpConn **out_conn) {
    if (url == NULL || out_conn == NULL) {
        return ERR_INVALID_ARG;
    }
#ifndef CLACK_HAVE_OPENSSL
    if (url->is_https) {
        return ERR_UNAVAILABLE;
    }
#endif
    HttpConn *c = calloc(1, sizeof(*c));
    if (c == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    c->fd = -1;
    ErrCode err = http_connect(url, allow_private, deadline_ms, &c->fd);
#ifdef CLACK_HAVE_OPENSSL
    if (err == ERR_OK && url->is_https) {
        err = http_tls_handshake(c, url->host, deadline_ms);
    }
#endif
    if (err != ERR_OK) {
        http_conn_close(&c);
        return err;
    }
    *out_conn = c;
    return ERR_OK;
}

void http_conn_close(HttpConn **conn) {
    if (conn == NULL || *conn == NULL) {
        return;
    }
    HttpConn *c = *conn;
#ifdef CLACK_HAVE_OPENSSL
    if (c->ssl != NULL) {
        SSL_shutdown(c->ssl);
        SSL_free(c->ssl);
        c->ssl = NULL;
    }
    if (c->ssl_ctx != NULL) {
        SSL_CTX_free(c->ssl_ctx);
        c->ssl_ctx = NULL;
    }
#endif
    if (c->fd >= 0) {
        plat_socket_close(c->fd);
    }
    free(c);
    *conn = NULL;
}

#ifdef CLACK_HAVE_OPENSSL
static int http_ssl_retry(HttpConn *c, int rc, uint64_t deadline_ms) {
    int ssl_err = SSL_get_error(c->ssl, rc);
    if (ssl_err == SSL_ERROR_WANT_READ) {
        return http_wait_fd(c->fd, POLLIN, deadline_ms) ? 1 : 0;
    }
    if (ssl_err == SSL_ERROR_WANT_WRITE) {
        return http_wait_fd(c->fd, POLLOUT, deadline_ms) ? 1 : 0;
    }
    if (ssl_err == SSL_ERROR_ZERO_RETURN) {
        return -2;
    }
    return -1;
}
#endif

ErrCode http_conn_write_all(HttpConn *c, const char *buf, size_t len, uint64_t deadline_ms) {
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > 65536u) {
            chunk = 65536u;
        }
#ifdef CLACK_HAVE_OPENSSL
        if (c->ssl != NULL) {
            int n = SSL_write(c->ssl, buf + sent, (int)chunk);
            if (n > 0) {
                sent += (size_t)n;
                continue;
            }
            int retry = http_ssl_retry(c, n, deadline_ms);
            if (retry == 1) {
                continue;
            }
            return (retry == 0) ? ERR_TIMEOUT : ERR_IO;
        }
#endif
        ssize_t n = plat_send(c->fd, buf + sent, chunk);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if (!http_wait_fd(c->fd, POLLOUT, deadline_ms)) {
                return ERR_TIMEOUT;
            }
            continue;
        }
        return ERR_IO;
    }
    return ERR_OK;
}

long http_conn_read(HttpConn *c, char *buf, size_t cap, uint64_t deadline_ms) {
    if (cap > 65536u) {
        cap = 65536u;
    }
    for (;;) {
#ifdef CLACK_HAVE_OPENSSL
        if (c->ssl != NULL) {
            int n = SSL_read(c->ssl, buf, (int)cap);
            if (n > 0) {
                return (long)n;
            }
            int retry = http_ssl_retry(c, n, deadline_ms);
            if (retry == 1) {
                continue;
            }
            return (retry == -2) ? 0 : -1;
        }
#endif
        ssize_t n = plat_recv(c->fd, buf, cap);
        if (n >= 0) {
            return (long)n;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            if (!http_wait_fd(c->fd, POLLIN, deadline_ms)) {
                return -1;
            }
            continue;
        }
        return -1;
    }
}

static bool http_ci_prefix(const char *s, size_t len, const char *lit) {
    size_t lit_len = strlen(lit);
    if (len < lit_len) {
        return false;
    }
    for (size_t i = 0; i < lit_len; i++) {
        char a = s[i];
        char b = lit[i];
        if (a >= 'A' && a <= 'Z') {
            a = (char)(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = (char)(b - 'A' + 'a');
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

bool http_find_header(StrSlice headers, const char *name, char *out, size_t cap) {
    if (cap == 0) {
        return false;
    }
    size_t nlen = strlen(name);
    size_t pos = 0;
    while (pos < headers.len) {
        size_t eol = pos;
        while (eol < headers.len && headers.ptr[eol] != '\n') {
            eol++;
        }
        size_t line_len = eol - pos;
        if (line_len > 0 && headers.ptr[pos + line_len - 1u] == '\r') {
            line_len--;
        }
        if (line_len > nlen + 1u && http_ci_prefix(&headers.ptr[pos], line_len, name) &&
            headers.ptr[pos + nlen] == ':') {
            size_t v = pos + nlen + 1u;
            while (v < pos + line_len && (headers.ptr[v] == ' ' || headers.ptr[v] == '\t')) {
                v++;
            }
            size_t vlen = (pos + line_len) - v;
            if (vlen >= cap) {
                vlen = cap - 1u;
            }
            memcpy(out, &headers.ptr[v], vlen);
            out[vlen] = '\0';
            return true;
        }
        pos = (eol < headers.len) ? (eol + 1u) : headers.len;
    }
    return false;
}

int http_parse_status(StrSlice headers) {
    const char *sp = memchr(headers.ptr, ' ', headers.len);
    if (sp == NULL) {
        return 0;
    }
    size_t at = (size_t)(sp - headers.ptr);
    if (at + 4u > headers.len) {
        return 0;
    }
    int code = 0;
    for (size_t i = 1; i <= 3u; i++) {
        char c = headers.ptr[at + i];
        if (c < '0' || c > '9') {
            return 0;
        }
        code = code * 10 + (c - '0');
    }
    return code;
}

typedef struct {
    char *head;
    size_t head_len;
    size_t header_end;
    char redirect[UNFURL_MAX_URL_BYTES];
} HttpResponse;

static ErrCode http_send_get(HttpConn *conn, const UnfurlParsedUrl *url, const HttpGetOptions *opts,
                             uint64_t deadline_ms) {
    char req[2048];
    int req_len = snprintf(req, sizeof(req),
                           "GET %s HTTP/1.0\r\n"
                           "Host: %s\r\n"
                           "User-Agent: Clack/1.0\r\n"
                           "Accept: %s\r\n"
                           "Accept-Encoding: identity\r\n"
                           "Connection: close\r\n\r\n",
                           url->path, url->host, (opts->accept != NULL) ? opts->accept : "*/*");
    if (req_len <= 0 || (size_t)req_len >= sizeof(req)) {
        return ERR_INVALID_ARG;
    }
    return http_conn_write_all(conn, req, (size_t)req_len, deadline_ms);
}

static ErrCode http_read_head(HttpConn *conn, HttpResponse *resp, uint64_t deadline_ms) {
    while (resp->head_len < HTTP_MAX_HEADER_BYTES) {
        long n = http_conn_read(conn, &resp->head[resp->head_len], HTTP_MAX_HEADER_BYTES - resp->head_len,
                                deadline_ms);
        if (n <= 0) {
            return (http_remaining_ms(deadline_ms) <= 0) ? ERR_TIMEOUT : ERR_IO;
        }
        resp->head_len += (size_t)n;
        resp->head[resp->head_len] = '\0';
        const char *sep = strstr(resp->head, "\r\n\r\n");
        if (sep != NULL) {
            resp->header_end = (size_t)(sep - resp->head) + 4u;
            return ERR_OK;
        }
    }
    return ERR_MALFORMED_PACKET;
}

static ErrCode http_take_redirect(const UnfurlParsedUrl *url, StrSlice headers, HttpResponse *resp) {
    char loc[UNFURL_MAX_URL_BYTES];
    if (!http_find_header(headers, "Location", loc, sizeof(loc)) || loc[0] == '\0') {
        return ERR_IO;
    }
    int written = 0;
    if (loc[0] == '/' && loc[1] != '/') {
        written = snprintf(resp->redirect, sizeof(resp->redirect), "%s://%s:%u%s",
                           url->is_https ? "https" : "http", url->host, (unsigned)url->port, loc);
    } else {
        written = snprintf(resp->redirect, sizeof(resp->redirect), "%s", loc);
    }
    if (written < 0 || (size_t)written >= sizeof(resp->redirect)) {
        resp->redirect[0] = '\0';
        return ERR_IO;
    }
    return ERR_OK;
}

static ErrCode http_check_length(StrSlice headers, uint64_t max_body, uint64_t *out_declared) {
    char value[32];
    *out_declared = UINT64_MAX;
    if (!http_find_header(headers, "Content-Length", value, sizeof(value))) {
        return ERR_OK;
    }
    char *end = NULL;
    errno = 0;
    unsigned long long declared = strtoull(value, &end, 10);
    if (errno != 0 || end == value || value[0] == '-') {
        return ERR_MALFORMED_PACKET;
    }
    *out_declared = declared;
    return (declared > max_body) ? ERR_TOO_LARGE : ERR_OK;
}

static ErrCode http_stream_body(HttpConn *conn, HttpResponse *resp, const HttpGetOptions *opts, HttpSinkFn sink,
                                void *sink_ctx, uint64_t declared, uint64_t deadline_ms) {
    uint64_t total = resp->head_len - resp->header_end;
    if (total > opts->max_body_bytes) {
        return ERR_TOO_LARGE;
    }
    ErrCode err = ERR_OK;
    if (total > 0) {
        err = sink(sink_ctx, (const uint8_t *)&resp->head[resp->header_end], (size_t)total);
    }
    while (err == ERR_OK && total < declared) {
        char chunk[16384];
        long n = http_conn_read(conn, chunk, sizeof(chunk), deadline_ms);
        if (n == 0) {
            break;
        }
        if (n < 0) {
            return (http_remaining_ms(deadline_ms) <= 0) ? ERR_TIMEOUT : ERR_IO;
        }
        total += (uint64_t)n;
        if (total > opts->max_body_bytes) {
            return ERR_TOO_LARGE;
        }
        err = sink(sink_ctx, (const uint8_t *)chunk, (size_t)n);
    }
    return err;
}

static ErrCode http_get_once(const UnfurlParsedUrl *url, const HttpGetOptions *opts, HttpSinkFn sink,
                             void *sink_ctx, uint64_t deadline_ms, HttpResponse *resp) {
    HttpConn *conn = NULL;
    ErrCode err = http_conn_open(url, opts->allow_private, deadline_ms, &conn);
    if (err != ERR_OK) {
        return err;
    }
    err = http_send_get(conn, url, opts, deadline_ms);
    if (err == ERR_OK) {
        err = http_read_head(conn, resp, deadline_ms);
    }
    if (err == ERR_OK) {
        StrSlice headers = str_make(resp->head, resp->header_end);
        int status = http_parse_status(headers);
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            err = http_take_redirect(url, headers, resp);
        } else if (status < 200 || status >= 300) {
            err = ERR_IO;
        } else {
            uint64_t declared = 0;
            err = http_check_length(headers, opts->max_body_bytes, &declared);
            if (err == ERR_OK) {
                err = http_stream_body(conn, resp, opts, sink, sink_ctx, declared, deadline_ms);
            }
        }
    }
    http_conn_close(&conn);
    return err;
}

ErrCode http_get(StrSlice url, const HttpGetOptions *opts, HttpSinkFn sink, void *sink_ctx) {
    if (opts == NULL || sink == NULL || opts->max_body_bytes == 0) {
        return ERR_INVALID_ARG;
    }
    HttpResponse resp = {0};
    resp.head = malloc(HTTP_MAX_HEADER_BYTES + 1u);
    if (resp.head == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    char current[UNFURL_MAX_URL_BYTES] = {0};
    ErrCode err = (url.len < sizeof(current)) ? ERR_OK : ERR_INVALID_ARG;
    if (err == ERR_OK) {
        memcpy(current, url.ptr, url.len);
    }
    uint64_t deadline_ms = http_now_ms() + opts->timeout_ms;
    for (uint32_t hop = 0; err == ERR_OK; hop++) {
        UnfurlParsedUrl parsed = {0};
        if (!unfurl_parse_url(str_from_cstr(current), &parsed) || (opts->require_https && !parsed.is_https)) {
            err = ERR_FORBIDDEN;
            break;
        }
        resp.head_len = 0;
        resp.header_end = 0;
        resp.redirect[0] = '\0';
        err = http_get_once(&parsed, opts, sink, sink_ctx, deadline_ms, &resp);
        if (err != ERR_OK || resp.redirect[0] == '\0') {
            break;
        }
        if (hop >= opts->max_redirects) {
            err = ERR_LIMIT_REACHED;
            break;
        }
        snprintf(current, sizeof(current), "%s", resp.redirect);
    }
    free(resp.head);
    resp.head = NULL;
    return err;
}

static ErrCode http_send_form(HttpConn *conn, const UnfurlParsedUrl *url, StrSlice form, const HttpGetOptions *opts,
                              uint64_t deadline_ms) {
    bool is_ipv6 = strchr(url->host, ':') != NULL;
    char port[8] = {0};
    if (url->port != (url->is_https ? 443u : 80u)) {
        snprintf(port, sizeof(port), ":%u", (unsigned)url->port);
    }
    char head[2048];
    int head_len = snprintf(head, sizeof(head),
                            "POST %s HTTP/1.0\r\n"
                            "Host: %s%s%s%s\r\n"
                            "User-Agent: Clack/1.0\r\n"
                            "Accept: %s\r\n"
                            "Accept-Encoding: identity\r\n"
                            "Content-Type: application/x-www-form-urlencoded\r\n"
                            "Content-Length: %zu\r\n"
                            "Connection: close\r\n\r\n",
                            url->path, is_ipv6 ? "[" : "", url->host, is_ipv6 ? "]" : "", port,
                            (opts->accept != NULL) ? opts->accept : "*/*", form.len);
    if (head_len <= 0 || (size_t)head_len >= sizeof(head)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = http_conn_write_all(conn, head, (size_t)head_len, deadline_ms);
    return (err == ERR_OK) ? http_conn_write_all(conn, form.ptr, form.len, deadline_ms) : err;
}

static ErrCode http_read_reply(HttpConn *conn, HttpResponse *resp, const HttpGetOptions *opts, HttpSinkFn sink,
                               void *sink_ctx, uint64_t deadline_ms) {
    ErrCode err = http_read_head(conn, resp, deadline_ms);
    if (err != ERR_OK) {
        return err;
    }
    StrSlice headers = str_make(resp->head, resp->header_end);
    int status = http_parse_status(headers);
    char encoding[32];
    if (status < 200 || status >= 300) {
        return ERR_IO;
    }
    if (http_find_header(headers, "Transfer-Encoding", encoding, sizeof(encoding))) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    uint64_t declared = 0;
    err = http_check_length(headers, opts->max_body_bytes, &declared);
    return (err == ERR_OK) ? http_stream_body(conn, resp, opts, sink, sink_ctx, declared, deadline_ms) : err;
}

ErrCode http_post_form(StrSlice url, StrSlice form, const HttpGetOptions *opts, HttpSinkFn sink, void *sink_ctx) {
    if (opts == NULL || sink == NULL || opts->max_body_bytes == 0 || form.ptr == NULL || form.len == 0) {
        return ERR_INVALID_ARG;
    }
    UnfurlParsedUrl parsed = {0};
    if (!unfurl_parse_url(url, &parsed) || (opts->require_https && !parsed.is_https)) {
        return ERR_FORBIDDEN;
    }
    HttpResponse resp = {0};
    resp.head = calloc(1, HTTP_MAX_HEADER_BYTES + 1u);
    if (resp.head == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    uint64_t deadline_ms = http_now_ms() + opts->timeout_ms;
    HttpConn *conn = NULL;
    ErrCode err = http_conn_open(&parsed, opts->allow_private, deadline_ms, &conn);
    if (err == ERR_OK) {
        err = http_send_form(conn, &parsed, form, opts, deadline_ms);
    }
    if (err == ERR_OK) {
        err = http_read_reply(conn, &resp, opts, sink, sink_ctx, deadline_ms);
    }
    http_conn_close(&conn);
    crypto_wipe(resp.head, HTTP_MAX_HEADER_BYTES + 1u);
    free(resp.head);
    resp.head = NULL;
    return err;
}
