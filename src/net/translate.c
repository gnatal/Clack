#include "net/translate.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifdef CLACK_HAVE_OPENSSL
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

#include "core/queue.h"
#include "core/unicode.h"

#define TRANSLATE_QUEUE_CAP        32u
#define TRANSLATE_MAX_HEADER_BYTES 16384u

// ===========================================================================
// Validation & JSON helpers
// ===========================================================================

bool translate_validate_url(StrSlice url, UnfurlParsedUrl *out) {
    if (url.ptr == NULL || url.len == 0 || url.len >= TRANSLATE_MAX_URL_BYTES) {
        return false;
    }
    return unfurl_parse_url(url, out);
}

static bool translate_ipv4_is_allowed(uint32_t ip) {
    uint8_t a = (uint8_t)(ip >> 24);
    uint8_t b = (uint8_t)((ip >> 16) & 0xFFu);
    if (a == 0u) {
        return false;  // 0.0.0.0/8 ("this" network)
    }
    if (a == 169u && b == 254u) {
        return false;  // 169.254.0.0/16 (link-local / cloud metadata)
    }
    if (a >= 224u) {
        return false;  // Multicast & reserved
    }
    return true;       // Permits 127.0.0.0/8, RFC1918 (self-hosted LAN), and public IPs.
}

static bool translate_ipv6_is_allowed(const uint8_t addr[16]) {
    if (addr == NULL) {
        return false;
    }
    bool all_zero = true;
    for (size_t i = 0; i < 16u; i++) {
        if (addr[i] != 0u) {
            all_zero = false;
            break;
        }
    }
    if (all_zero) {
        return false;  // :: unspecified
    }
    bool is_v4_mapped = true;
    for (size_t i = 0; i < 10u; i++) {
        if (addr[i] != 0u) {
            is_v4_mapped = false;
            break;
        }
    }
    if (is_v4_mapped && addr[10] == 0xFFu && addr[11] == 0xFFu) {
        uint32_t v4 = ((uint32_t)addr[12] << 24) | ((uint32_t)addr[13] << 16) |
                      ((uint32_t)addr[14] << 8) | (uint32_t)addr[15];
        return translate_ipv4_is_allowed(v4);
    }
    // Block link-local fe80::/10, site-local fec0::/10, and multicast ff00::/8.
    if (addr[0] == 0xFEu && ((addr[1] & 0xC0u) == 0x80u || (addr[1] & 0xC0u) == 0xC0u)) {
        return false;
    }
    if (addr[0] == 0xFFu) {
        return false;
    }
    return true;
}

bool translate_sockaddr_is_allowed(const struct sockaddr *sa) {
    if (sa == NULL) {
        return false;
    }
    if (sa->sa_family == AF_INET) {
        struct sockaddr_in sin;
        memcpy(&sin, sa, sizeof(sin));
        return translate_ipv4_is_allowed(ntohl(sin.sin_addr.s_addr));
    }
    if (sa->sa_family == AF_INET6) {
        struct sockaddr_in6 sin6;
        memcpy(&sin6, sa, sizeof(sin6));
        return translate_ipv6_is_allowed(sin6.sin6_addr.s6_addr);
    }
    return false;
}

bool translate_lang_is_valid(StrSlice lang) {
    if (lang.ptr == NULL || lang.len < 2u || lang.len > 12u) {
        return false;
    }
    for (size_t i = 0; i < lang.len; i++) {
        char c = lang.ptr[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (i > 0 && c == '-');
        if (!ok) {
            return false;
        }
    }
    return true;
}

static bool tr_append_ch(char *out, size_t cap, size_t *pos, char c) {
    if (*pos + 1u >= cap) {
        return false;
    }
    out[(*pos)++] = c;
    return true;
}

static bool tr_append_str(char *out, size_t cap, size_t *pos, const char *s, size_t len) {
    if (len > cap - 1u - *pos) {
        return false;
    }
    if (len > 0) {
        memcpy(out + *pos, s, len);
        *pos += len;
    }
    return true;
}

static bool tr_append_json_escaped(char *out, size_t cap, size_t *pos, StrSlice text) {
    static const char HEX[] = "0123456789abcdef";
    for (size_t i = 0; i < text.len; i++) {
        unsigned char c = (unsigned char)text.ptr[i];
        if (c == '"' || c == '\\') {
            if (!tr_append_ch(out, cap, pos, '\\') || !tr_append_ch(out, cap, pos, (char)c)) {
                return false;
            }
        } else if (c == '\n') {
            if (!tr_append_str(out, cap, pos, "\\n", 2u)) { return false; }
        } else if (c == '\r') {
            if (!tr_append_str(out, cap, pos, "\\r", 2u)) { return false; }
        } else if (c == '\t') {
            if (!tr_append_str(out, cap, pos, "\\t", 2u)) { return false; }
        } else if (c < 0x20u || c == 0x7Fu) {
            char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0Fu], HEX[c & 0x0Fu]};
            if (!tr_append_str(out, cap, pos, esc, sizeof(esc))) {
                return false;
            }
        } else {
            if (!tr_append_ch(out, cap, pos, (char)c)) {
                return false;
            }
        }
    }
    return true;
}

ErrCode translate_build_request_json(StrSlice text, StrSlice target_lang,
                                     char *out, size_t cap, size_t *out_len) {
    if (out == NULL || cap == 0 || out_len == NULL || text.ptr == NULL || text.len == 0 ||
        text.len > TRANSLATE_MAX_INPUT_BYTES || !utf8_is_valid(text.ptr, text.len) ||
        !translate_lang_is_valid(target_lang)) {
        return ERR_INVALID_ARG;
    }
    size_t pos = 0;
    if (!tr_append_str(out, cap, &pos, "{\"q\":\"", 6u) ||
        !tr_append_json_escaped(out, cap, &pos, text) ||
        !tr_append_str(out, cap, &pos, "\",\"source\":\"auto\",\"target\":\"", 28u) ||
        !tr_append_str(out, cap, &pos, target_lang.ptr, target_lang.len) ||
        !tr_append_str(out, cap, &pos, "\",\"format\":\"text\"}", 18u)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    out[pos] = '\0';
    *out_len = pos;
    return ERR_OK;
}

// ===========================================================================
// Response JSON parser (iterative, bounded, extracts "translatedText")
// ===========================================================================

static void tr_skip_ws(StrSlice s, size_t *pos) {
    while (*pos < s.len &&
           (s.ptr[*pos] == ' ' || s.ptr[*pos] == '\t' || s.ptr[*pos] == '\r' || s.ptr[*pos] == '\n')) {
        (*pos)++;
    }
}

static bool tr_hex_digit(char c, uint32_t *out) {
    if (c >= '0' && c <= '9') { *out = (uint32_t)(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { *out = (uint32_t)(10 + (c - 'a')); return true; }
    if (c >= 'A' && c <= 'F') { *out = (uint32_t)(10 + (c - 'A')); return true; }
    return false;
}

static bool tr_parse_hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4u; i++) {
        uint32_t d = 0;
        if (!tr_hex_digit(p[i], &d)) {
            return false;
        }
        v = (v << 4) | d;
    }
    *out = v;
    return true;
}

static bool tr_append_utf8(char *out, size_t cap, size_t *pos, uint32_t cp) {
    if (cp == '\n' || cp == '\t') {
        return tr_append_ch(out, cap, pos, (char)cp);
    }
    if (cp < 0x20u || cp == 0x7Fu || unicode_is_bidi_control(cp) ||
        (cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
        return true;  // Strip unsafe control / bidi / invalid surrogate code points.
    }
    char buf[4];
    size_t n = 0;
    if (cp <= 0x7Fu) {
        buf[0] = (char)cp;
        n = 1u;
    } else if (cp <= 0x7FFu) {
        buf[0] = (char)(0xC0u | (cp >> 6));
        buf[1] = (char)(0x80u | (cp & 0x3Fu));
        n = 2u;
    } else if (cp <= 0xFFFFu) {
        buf[0] = (char)(0xE0u | (cp >> 12));
        buf[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[2] = (char)(0x80u | (cp & 0x3Fu));
        n = 3u;
    } else {
        buf[0] = (char)(0xF0u | (cp >> 18));
        buf[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        buf[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[3] = (char)(0x80u | (cp & 0x3Fu));
        n = 4u;
    }
    return tr_append_str(out, cap, pos, buf, n);
}

static bool tr_read_json_string(StrSlice s, size_t *pos, char *out, size_t cap, size_t *out_len) {
    tr_skip_ws(s, pos);
    if (*pos >= s.len || s.ptr[*pos] != '"') {
        return false;
    }
    (*pos)++;
    size_t w = 0;
    while (*pos < s.len) {
        char c = s.ptr[(*pos)++];
        if (c == '"') {
            if (out != NULL && cap > 0) {
                out[w] = '\0';
            }
            if (out_len != NULL) {
                *out_len = w;
            }
            return true;
        }
        if ((unsigned char)c < 0x20u) {
            return false;
        }
        if (c == '\\') {
            if (*pos >= s.len) {
                return false;
            }
            char e = s.ptr[(*pos)++];
            if (e == '"' || e == '\\' || e == '/') {
                if (out != NULL) { tr_append_ch(out, cap, &w, e); }
            } else if (e == 'n') {
                if (out != NULL) { tr_append_ch(out, cap, &w, '\n'); }
            } else if (e == 'r') {
                continue;
            } else if (e == 't') {
                if (out != NULL) { tr_append_ch(out, cap, &w, '\t'); }
            } else if (e == 'b' || e == 'f') {
                continue;
            } else if (e == 'u') {
                if (*pos + 4u > s.len) {
                    return false;
                }
                uint32_t cp = 0;
                if (!tr_parse_hex4(s.ptr + *pos, &cp)) {
                    return false;
                }
                *pos += 4u;
                if (cp >= 0xD800u && cp <= 0xDBFFu && *pos + 6u <= s.len &&
                    s.ptr[*pos] == '\\' && s.ptr[*pos + 1u] == 'u') {
                    uint32_t low = 0;
                    if (tr_parse_hex4(s.ptr + *pos + 2u, &low) && low >= 0xDC00u && low <= 0xDFFFu) {
                        *pos += 6u;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    }
                }
                if (out != NULL) {
                    tr_append_utf8(out, cap, &w, cp);
                }
            } else {
                return false;
            }
        } else {
            uint32_t cp = 0;
            size_t step = utf8_decode(s.ptr, s.len, *pos - 1u, &cp);
            if (step == 0) {
                return false;
            }
            *pos += step - 1u;
            if (out != NULL) {
                tr_append_utf8(out, cap, &w, cp);
            }
        }
    }
    return false;
}

static bool tr_skip_json_value(StrSlice s, size_t *pos) {
    tr_skip_ws(s, pos);
    if (*pos >= s.len) {
        return false;
    }
    char c = s.ptr[*pos];
    if (c == '"') {
        return tr_read_json_string(s, pos, NULL, 0, NULL);
    }
    if (c == '{' || c == '[') {
        int depth = 0;
        while (*pos < s.len && depth <= 32) {
            char cur = s.ptr[*pos];
            if (cur == '"') {
                if (!tr_read_json_string(s, pos, NULL, 0, NULL)) {
                    return false;
                }
                continue;
            }
            if (cur == '{' || cur == '[') {
                depth++;
            } else if (cur == '}' || cur == ']') {
                depth--;
                (*pos)++;
                if (depth == 0) {
                    return true;
                }
                continue;
            }
            (*pos)++;
        }
        return false;
    }
    size_t start = *pos;
    while (*pos < s.len && s.ptr[*pos] != ',' && s.ptr[*pos] != '}' && s.ptr[*pos] != ']' &&
           s.ptr[*pos] != ' ' && s.ptr[*pos] != '\n' && s.ptr[*pos] != '\r' && s.ptr[*pos] != '\t') {
        (*pos)++;
    }
    return *pos > start;
}

bool translate_parse_response_json(StrSlice json, char *out_text, size_t out_cap, size_t *out_len) {
    if (out_text == NULL || out_cap < 2u || out_len == NULL || json.ptr == NULL ||
        json.len == 0 || json.len > TRANSLATE_MAX_RESP_BYTES || !utf8_is_valid(json.ptr, json.len)) {
        return false;
    }
    out_text[0] = '\0';
    *out_len = 0;
    size_t pos = 0;
    tr_skip_ws(json, &pos);
    if (pos >= json.len || json.ptr[pos] != '{') {
        return false;
    }
    pos++;
    bool found = false;
    for (;;) {
        tr_skip_ws(json, &pos);
        if (pos >= json.len) {
            return false;
        }
        if (json.ptr[pos] == '}') {
            pos++;
            break;
        }
        char key[64];
        size_t klen = 0;
        if (!tr_read_json_string(json, &pos, key, sizeof(key), &klen)) {
            return false;
        }
        tr_skip_ws(json, &pos);
        if (pos >= json.len || json.ptr[pos] != ':') {
            return false;
        }
        pos++;
        if (strcmp(key, "translatedText") == 0) {
            size_t tlen = 0;
            if (!tr_read_json_string(json, &pos, out_text, out_cap, &tlen) ||
                !utf8_is_valid(out_text, tlen)) {
                return false;
            }
            *out_len = tlen;
            found = tlen > 0;
        } else if (!tr_skip_json_value(json, &pos)) {
            return false;
        }
        tr_skip_ws(json, &pos);
        if (pos < json.len && json.ptr[pos] == ',') {
            pos++;
            continue;
        }
        if (pos < json.len && json.ptr[pos] == '}') {
            pos++;
            break;
        }
        return false;
    }
    return found;
}

// ===========================================================================
// HTTP/HTTPS client & chunked transfer decoder
// ===========================================================================

static uint64_t tr_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000L);
}

static bool tr_wait_fd(int fd, short events, uint64_t deadline_ms) {
    uint64_t now = tr_now_ms();
    if (now >= deadline_ms) {
        return false;
    }
    int rem = (int)(deadline_ms - now);
    if (rem > 5000) {
        rem = 5000;
    }
    struct pollfd pfd = {.fd = fd, .events = events, .revents = 0};
    int rc = poll(&pfd, 1, rem);
    return rc > 0 && (pfd.revents & (events | POLLERR | POLLHUP)) != 0;
}

typedef struct {
    int fd;
    bool is_tls;
#ifdef CLACK_HAVE_OPENSSL
    SSL_CTX *ctx;
    SSL *ssl;
#endif
} TrConn;

static void tr_conn_close(TrConn *c) {
#ifdef CLACK_HAVE_OPENSSL
    if (c->ssl != NULL) {
        SSL_shutdown(c->ssl);
        SSL_free(c->ssl);
        c->ssl = NULL;
    }
    if (c->ctx != NULL) {
        SSL_CTX_free(c->ctx);
        c->ctx = NULL;
    }
#endif
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
}

static ErrCode tr_conn_write_all(TrConn *c, const char *buf, size_t len, uint64_t deadline_ms) {
    size_t sent = 0;
    while (sent < len) {
        if (tr_now_ms() >= deadline_ms) {
            return ERR_TIMEOUT;
        }
        ssize_t n = 0;
#ifdef CLACK_HAVE_OPENSSL
        if (c->is_tls) {
            int rc = SSL_write(c->ssl, buf + sent, (int)(len - sent));
            if (rc > 0) {
                sent += (size_t)rc;
                continue;
            }
            int ssl_err = SSL_get_error(c->ssl, rc);
            if (ssl_err == SSL_ERROR_WANT_READ && tr_wait_fd(c->fd, POLLIN, deadline_ms)) { continue; }
            if (ssl_err == SSL_ERROR_WANT_WRITE && tr_wait_fd(c->fd, POLLOUT, deadline_ms)) { continue; }
            return ERR_IO;
        }
#endif
        n = send(c->fd, buf + sent, len - sent, 0);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) &&
            tr_wait_fd(c->fd, POLLOUT, deadline_ms)) {
            continue;
        }
        return ERR_IO;
    }
    return ERR_OK;
}

static ssize_t tr_conn_read(TrConn *c, char *buf, size_t cap, uint64_t deadline_ms) {
    for (;;) {
        if (tr_now_ms() >= deadline_ms) {
            return -1;
        }
#ifdef CLACK_HAVE_OPENSSL
        if (c->is_tls) {
            int rc = SSL_read(c->ssl, buf, (int)cap);
            if (rc > 0) {
                return (ssize_t)rc;
            }
            int ssl_err = SSL_get_error(c->ssl, rc);
            if (ssl_err == SSL_ERROR_ZERO_RETURN) {
                return 0;
            }
            if (ssl_err == SSL_ERROR_WANT_READ && tr_wait_fd(c->fd, POLLIN, deadline_ms)) { continue; }
            if (ssl_err == SSL_ERROR_WANT_WRITE && tr_wait_fd(c->fd, POLLOUT, deadline_ms)) { continue; }
            return -1;
        }
#endif
        ssize_t n = recv(c->fd, buf, cap, 0);
        if (n >= 0) {
            return n;
        }
        if ((errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) &&
            tr_wait_fd(c->fd, POLLIN, deadline_ms)) {
            continue;
        }
        return -1;
    }
}

static ErrCode tr_connect_safe(const UnfurlParsedUrl *parsed, uint64_t deadline_ms, int *out_fd) {
    char port_buf[16];
    snprintf(port_buf, sizeof(port_buf), "%u", (unsigned)parsed->port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(parsed->host, port_buf, &hints, &res) != 0 || res == NULL) {
        return ERR_NET;
    }
    ErrCode last_err = ERR_FORBIDDEN;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        if (!translate_sockaddr_is_allowed(ai->ai_addr)) {
            continue;
        }
        int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            last_err = ERR_NET;
            continue;
        }
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
            close(fd);
            last_err = ERR_IO;
            continue;
        }
        int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc == 0 || (rc < 0 && errno == EINPROGRESS && tr_wait_fd(fd, POLLOUT, deadline_ms))) {
            int so_err = 0;
            socklen_t slen = sizeof(so_err);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
                freeaddrinfo(res);
                *out_fd = fd;
                return ERR_OK;
            }
        }
        close(fd);
        last_err = ERR_NET;
    }
    freeaddrinfo(res);
    return last_err;
}

static bool tr_ci_contains(StrSlice hay, const char *needle) {
    size_t nlen = strlen(needle);
    if (hay.len < nlen) {
        return false;
    }
    for (size_t i = 0; i <= hay.len - nlen; i++) {
        bool match = true;
        for (size_t j = 0; j < nlen; j++) {
            char a = hay.ptr[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') { a = (char)(a + ('a' - 'A')); }
            if (b >= 'A' && b <= 'Z') { b = (char)(b + ('a' - 'A')); }
            if (a != b) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

static bool tr_unchunk(StrSlice body, char *out, size_t cap, size_t *out_len) {
    size_t pos = 0;
    size_t w = 0;
    while (pos < body.len) {
        size_t line_start = pos;
        while (pos < body.len && body.ptr[pos] != '\n') {
            pos++;
        }
        if (pos >= body.len) {
            return false;
        }
        size_t line_end = pos;
        if (line_end > line_start && body.ptr[line_end - 1u] == '\r') {
            line_end--;
        }
        pos++;
        size_t chunk_len = 0;
        bool got_hex = false;
        for (size_t i = line_start; i < line_end; i++) {
            char c = body.ptr[i];
            if (c == ';') {
                break;
            }
            uint32_t d = 0;
            if (!tr_hex_digit(c, &d)) {
                return false;
            }
            got_hex = true;
            if (chunk_len > (TRANSLATE_MAX_RESP_BYTES - d) / 16u) {
                return false;
            }
            chunk_len = chunk_len * 16u + d;
        }
        if (!got_hex) {
            return false;
        }
        if (chunk_len == 0) {
            out[w] = '\0';
            *out_len = w;
            return true;
        }
        if (chunk_len > body.len - pos || chunk_len > cap - 1u - w) {
            return false;
        }
        memcpy(out + w, body.ptr + pos, chunk_len);
        w += chunk_len;
        pos += chunk_len;
        if (pos + 2u <= body.len && body.ptr[pos] == '\r' && body.ptr[pos + 1u] == '\n') {
            pos += 2u;
        } else if (pos < body.len && body.ptr[pos] == '\n') {
            pos += 1u;
        }
    }
    return false;
}

ErrCode translate_fetch_sync(StrSlice url, StrSlice target_lang, StrSlice text,
                             char *out_text, size_t out_cap, size_t *out_len) {
    if (out_text == NULL || out_cap < 2u || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_len = 0;
    out_text[0] = '\0';
    UnfurlParsedUrl parsed = {0};
    if (!translate_validate_url(url, &parsed) || !translate_lang_is_valid(target_lang)) {
        return ERR_INVALID_ARG;
    }
#ifndef CLACK_HAVE_OPENSSL
    if (parsed.is_https) {
        return ERR_UNAVAILABLE;
    }
#endif
    size_t body_cap = TRANSLATE_MAX_INPUT_BYTES * 2u + 256u;
    char *json_body = malloc(body_cap);
    if (json_body == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t json_len = 0;
    ErrCode err = translate_build_request_json(text, target_lang, json_body, body_cap, &json_len);
    if (err != ERR_OK) {
        free(json_body);
        return err;
    }

    uint64_t deadline = tr_now_ms() + TRANSLATE_TIMEOUT_MS;
    int fd = -1;
    err = tr_connect_safe(&parsed, deadline, &fd);
    if (err != ERR_OK) {
        free(json_body);
        return err;
    }
    TrConn conn = {.fd = fd, .is_tls = parsed.is_https};
#ifdef CLACK_HAVE_OPENSSL
    if (parsed.is_https) {
        conn.ctx = SSL_CTX_new(TLS_client_method());
        if (conn.ctx == NULL) {
            tr_conn_close(&conn);
            free(json_body);
            return ERR_CRYPTO;
        }
        SSL_CTX_set_default_verify_paths(conn.ctx);
        SSL_CTX_set_verify(conn.ctx, SSL_VERIFY_PEER, NULL);
        conn.ssl = SSL_new(conn.ctx);
        if (conn.ssl == NULL) {
            tr_conn_close(&conn);
            free(json_body);
            return ERR_CRYPTO;
        }
        (void)SSL_set_tlsext_host_name(conn.ssl, parsed.host);
        X509_VERIFY_PARAM *vparam = SSL_get0_param(conn.ssl);
        if (vparam != NULL) {
            (void)X509_VERIFY_PARAM_set1_host(vparam, parsed.host, 0);
        }
        SSL_set_fd(conn.ssl, conn.fd);
        for (;;) {
            int rc = SSL_connect(conn.ssl);
            if (rc == 1) {
                break;
            }
            int ssl_err = SSL_get_error(conn.ssl, rc);
            if (ssl_err == SSL_ERROR_WANT_READ && tr_wait_fd(conn.fd, POLLIN, deadline)) { continue; }
            if (ssl_err == SSL_ERROR_WANT_WRITE && tr_wait_fd(conn.fd, POLLOUT, deadline)) { continue; }
            tr_conn_close(&conn);
            free(json_body);
            return ERR_CRYPTO;
        }
    }
#endif

    char hdr[1536];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "POST %s HTTP/1.1\r\n"
                        "Host: %s\r\n"
                        "User-Agent: Clack/1.0\r\n"
                        "Content-Type: application/json\r\n"
                        "Accept: application/json\r\n"
                        "Accept-Encoding: identity\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        parsed.path, parsed.host, json_len);
    if (hlen <= 0 || (size_t)hlen >= sizeof(hdr)) {
        tr_conn_close(&conn);
        free(json_body);
        return ERR_INVALID_ARG;
    }
    err = tr_conn_write_all(&conn, hdr, (size_t)hlen, deadline);
    if (err == ERR_OK) {
        err = tr_conn_write_all(&conn, json_body, json_len, deadline);
    }
    free(json_body);
    if (err != ERR_OK) {
        tr_conn_close(&conn);
        return err;
    }

    size_t max_raw = TRANSLATE_MAX_HEADER_BYTES + TRANSLATE_MAX_RESP_BYTES;
    char *raw = malloc(max_raw + 1u);
    if (raw == NULL) {
        tr_conn_close(&conn);
        return ERR_OUT_OF_MEMORY;
    }
    size_t stored = 0;
    size_t header_end = 0;
    bool have_headers = false;
    while (stored < max_raw) {
        ssize_t n = tr_conn_read(&conn, raw + stored, max_raw - stored, deadline);
        if (n <= 0) {
            break;
        }
        stored += (size_t)n;
        raw[stored] = '\0';
        if (!have_headers) {
            const char *sep = strstr(raw, "\r\n\r\n");
            if (sep != NULL) {
                header_end = (size_t)(sep - raw) + 4u;
                have_headers = true;
            } else if (stored >= TRANSLATE_MAX_HEADER_BYTES) {
                break;
            }
        }
    }
    tr_conn_close(&conn);

    if (!have_headers || header_end < 12u) {
        free(raw);
        return ERR_MALFORMED_PACKET;
    }
    int status_code = 0;
    const char *sp = memchr(raw, ' ', header_end);
    if (sp != NULL && (size_t)(sp - raw) + 4u < header_end &&
        sp[1] >= '0' && sp[1] <= '9' && sp[2] >= '0' && sp[2] <= '9' && sp[3] >= '0' && sp[3] <= '9') {
        status_code = (sp[1] - '0') * 100 + (sp[2] - '0') * 10 + (sp[3] - '0');
    }
    if (status_code < 200 || status_code >= 300) {
        free(raw);
        return ERR_IO;
    }

    StrSlice headers = str_make(raw, header_end);
    StrSlice body = str_make(raw + header_end, stored - header_end);
    char *decoded = NULL;
    if (tr_ci_contains(headers, "transfer-encoding:") && tr_ci_contains(headers, "chunked")) {
        decoded = malloc(TRANSLATE_MAX_RESP_BYTES + 1u);
        size_t dlen = 0;
        if (decoded == NULL || !tr_unchunk(body, decoded, TRANSLATE_MAX_RESP_BYTES + 1u, &dlen)) {
            free(decoded);
            free(raw);
            return ERR_MALFORMED_PACKET;
        }
        body = str_make(decoded, dlen);
    }
    bool ok = translate_parse_response_json(body, out_text, out_cap, out_len);
    free(decoded);
    free(raw);
    return ok ? ERR_OK : ERR_MALFORMED_PACKET;
}

// ===========================================================================
// Background worker
// ===========================================================================

typedef struct {
    uint64_t message_id;
    char url[TRANSLATE_MAX_URL_BYTES];
    char lang[TRANSLATE_MAX_LANG_BYTES];
    char *text;
    size_t text_len;
} TranslateRequest;

struct TranslateWorker {
    Queue *requests;
    Queue *results;
    TranslateWakeFn wake_fn;
    void *wake_ctx;
    pthread_t thread;
    atomic_bool stopping;
    bool started;
};

static void *translate_thread_main(void *arg) {
    TranslateWorker *w = arg;
    while (!atomic_load(&w->stopping)) {
        TranslateRequest req = {0};
        if (queue_pop_wait(w->requests, &req, 100u) != ERR_OK) {
            continue;
        }
        if (atomic_load(&w->stopping)) {
            free(req.text);
            break;
        }
        char *out_buf = malloc(TRANSLATE_MAX_INPUT_BYTES + 1u);
        TranslateResult res = {0};
        res.message_id = req.message_id;
        snprintf(res.lang, sizeof(res.lang), "%s", req.lang);
        if (out_buf == NULL) {
            res.status = ERR_OUT_OF_MEMORY;
        } else {
            size_t out_len = 0;
            res.status = translate_fetch_sync(str_from_cstr(req.url), str_from_cstr(req.lang),
                                              str_make(req.text, req.text_len),
                                              out_buf, TRANSLATE_MAX_INPUT_BYTES + 1u, &out_len);
            if (res.status == ERR_OK) {
                res.text = out_buf;
                res.text_len = out_len;
            } else {
                free(out_buf);
            }
        }
        free(req.text);
        if (queue_try_push(w->results, &res) == ERR_OK) {
            if (w->wake_fn != NULL) {
                w->wake_fn(w->wake_ctx);
            }
        } else {
            translate_result_release(&res);
        }
    }
    return NULL;
}

ErrCode translate_worker_start(TranslateWakeFn wake_fn, void *wake_ctx, TranslateWorker **out_worker) {
    if (out_worker == NULL) {
        return ERR_INVALID_ARG;
    }
    TranslateWorker *w = calloc(1, sizeof(*w));
    if (w == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->wake_fn = wake_fn;
    w->wake_ctx = wake_ctx;
    atomic_init(&w->stopping, false);
    if (queue_create(TRANSLATE_QUEUE_CAP, sizeof(TranslateRequest), &w->requests) != ERR_OK ||
        queue_create(TRANSLATE_QUEUE_CAP, sizeof(TranslateResult), &w->results) != ERR_OK) {
        queue_destroy(&w->requests);
        queue_destroy(&w->results);
        free(w);
        return ERR_OUT_OF_MEMORY;
    }
    if (pthread_create(&w->thread, NULL, translate_thread_main, w) != 0) {
        queue_destroy(&w->requests);
        queue_destroy(&w->results);
        free(w);
        return ERR_IO;
    }
    w->started = true;
    *out_worker = w;
    return ERR_OK;
}

void translate_worker_stop(TranslateWorker **worker) {
    if (worker == NULL || *worker == NULL) {
        return;
    }
    TranslateWorker *w = *worker;
    atomic_store(&w->stopping, true);
    if (w->started) {
        pthread_join(w->thread, NULL);
    }
    TranslateRequest req = {0};
    while (w->requests != NULL && queue_try_pop(w->requests, &req) == ERR_OK) {
        free(req.text);
    }
    TranslateResult res = {0};
    while (w->results != NULL && queue_try_pop(w->results, &res) == ERR_OK) {
        translate_result_release(&res);
    }
    queue_destroy(&w->requests);
    queue_destroy(&w->results);
    free(w);
    *worker = NULL;
}

bool translate_worker_submit(TranslateWorker *worker, uint64_t message_id,
                             StrSlice url, StrSlice target_lang, StrSlice text) {
    UnfurlParsedUrl parsed = {0};
    if (worker == NULL || message_id == 0 || !translate_validate_url(url, &parsed) ||
        !translate_lang_is_valid(target_lang) || text.ptr == NULL || text.len == 0 ||
        text.len > TRANSLATE_MAX_INPUT_BYTES || !utf8_is_valid(text.ptr, text.len)) {
        return false;
    }
    char *copy = malloc(text.len + 1u);
    if (copy == NULL) {
        return false;
    }
    memcpy(copy, text.ptr, text.len);
    copy[text.len] = '\0';

    TranslateRequest req = {0};
    req.message_id = message_id;
    memcpy(req.url, url.ptr, url.len);
    req.url[url.len] = '\0';
    memcpy(req.lang, target_lang.ptr, target_lang.len);
    req.lang[target_lang.len] = '\0';
    req.text = copy;
    req.text_len = text.len;
    if (queue_try_push(worker->requests, &req) != ERR_OK) {
        free(copy);
        return false;
    }
    return true;
}

bool translate_worker_poll(TranslateWorker *worker, TranslateResult *out) {
    if (worker == NULL || out == NULL) {
        return false;
    }
    return queue_try_pop(worker->results, out) == ERR_OK;
}

void translate_result_release(TranslateResult *res) {
    if (res != NULL) {
        free(res->text);
        res->text = NULL;
        res->text_len = 0;
    }
}
