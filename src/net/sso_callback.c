#include "net/sso_callback.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "crypto/crypto.h"
#include "net/http_client.h"
#include "platform/plat_net.h"

#define SSO_MAX_REQUEST_BYTES 8192u
#define SSO_REQUEST_MS        1000u
#define SSO_MAX_STATE_BYTES   64u
#define SSO_POLL_MAX_MS       60000u

static const char CALLBACK_START[] = "GET /callback?";

static int sso_hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool sso_percent_decode(StrSlice in, bool allows_line_breaks, char *out, size_t cap) {
    size_t written = 0;
    for (size_t i = 0; i < in.len; i++) {
        char c = in.ptr[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            int high = (i + 2u < in.len) ? sso_hex_value(in.ptr[i + 1u]) : -1;
            int low = (i + 2u < in.len) ? sso_hex_value(in.ptr[i + 2u]) : -1;
            if (high < 0 || low < 0) {
                return false;
            }
            c = (char)(high * 16 + low);
            i += 2u;
        }
        bool is_line_break = allows_line_breaks && (c == '\r' || c == '\n');
        bool is_printable = (unsigned char)c >= 0x20u && (unsigned char)c <= 0x7Eu;
        if ((!is_printable && !is_line_break) || written + 1u >= cap) {
            return false;
        }
        out[written++] = c;
    }
    out[written] = '\0';
    return written > 0;
}

static bool sso_query_read(StrSlice query, const char *name, bool allows_line_breaks, char *out, size_t cap) {
    size_t name_len = strlen(name);
    size_t pos = 0;
    uint32_t matches = 0;
    bool is_valid = false;
    while (pos < query.len) {
        const char *amp = memchr(query.ptr + pos, '&', query.len - pos);
        size_t end = (amp != NULL) ? (size_t)(amp - query.ptr) : query.len;
        bool is_named = end - pos > name_len && memcmp(query.ptr + pos, name, name_len) == 0 &&
                        query.ptr[pos + name_len] == '=';
        if (is_named) {
            size_t value = pos + name_len + 1u;
            is_valid = sso_percent_decode(str_make(query.ptr + value, end - value), allows_line_breaks, out, cap);
            matches++;
        }
        pos = end + 1u;
    }
    return matches == 1u && is_valid;
}

bool sso_query_find(StrSlice query, const char *name, char *out, size_t cap) {
    return sso_query_read(query, name, false, out, cap);
}

bool sso_query_find_wrapped(StrSlice query, const char *name, char *out, size_t cap) {
    return sso_query_read(query, name, true, out, cap);
}

static bool sso_state_matches(StrSlice query, const char *expected) {
    char state[SSO_MAX_STATE_BYTES + 1] = {0};
    size_t len = strlen(expected);
    return len > 0 && sso_query_find(query, "state", state, sizeof(state)) && strlen(state) == len &&
           crypto_bytes_equal((const uint8_t *)state, (const uint8_t *)expected, len);
}

SsoCallbackKind sso_callback_parse(StrSlice request, const char *state, char out_code[SSO_MAX_CODE_BYTES + 1]) {
    size_t start = sizeof(CALLBACK_START) - 1u;
    if (request.len <= start || memcmp(request.ptr, CALLBACK_START, start) != 0) {
        return SSO_CALLBACK_OTHER;
    }
    const char *space = memchr(request.ptr + start, ' ', request.len - start);
    if (space == NULL) {
        return SSO_CALLBACK_OTHER;
    }
    StrSlice query = str_make(request.ptr + start, (size_t)(space - request.ptr) - start);
    if (!sso_state_matches(query, state)) {
        return SSO_CALLBACK_OTHER;
    }
    return sso_query_find(query, "code", out_code, SSO_MAX_CODE_BYTES + 1u) ? SSO_CALLBACK_CODE
                                                                           : SSO_CALLBACK_REFUSED;
}

static bool sso_is_unreserved(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
           c == '_' || c == '~';
}

bool sso_query_append(char *out, size_t cap, const char *name, const char *value) {
    size_t len = strlen(out);
    bool needs_separator = len > 0 && out[len - 1u] != '?' && out[len - 1u] != '&';
    int n = snprintf(out + len, cap - len, "%s%s=", needs_separator ? "&" : "", name);
    if (n < 0 || (size_t)n >= cap - len) {
        return false;
    }
    len += (size_t)n;
    for (size_t i = 0; value[i] != '\0'; i++) {
        bool is_plain = sso_is_unreserved(value[i]);
        n = is_plain ? snprintf(out + len, cap - len, "%c", value[i])
                     : snprintf(out + len, cap - len, "%%%02X", (unsigned)(unsigned char)value[i]);
        if (n < 0 || (size_t)n >= cap - len) {
            return false;
        }
        len += (size_t)n;
    }
    return true;
}

ErrCode sso_listener_open(int *out_fd, uint16_t *out_port) {
    int fd = plat_socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return ERR_NET;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = (socklen_t)sizeof(addr);
    bool is_open = plat_socket_set_nonblocking(fd) &&
                   plat_bind(fd, (const struct sockaddr *)&addr, len) == 0 && plat_listen(fd, 8) == 0 &&
                   plat_getsockname(fd, (struct sockaddr *)&addr, &len) == 0;
    if (!is_open) {
        plat_socket_close(fd);
        return ERR_NET;
    }
    *out_fd = fd;
    *out_port = ntohs(addr.sin_port);
    return ERR_OK;
}

static int sso_remaining_ms(uint64_t deadline_ms) {
    uint64_t now = http_now_ms();
    uint64_t left = (deadline_ms > now) ? deadline_ms - now : 0u;
    return (left > SSO_POLL_MAX_MS) ? (int)SSO_POLL_MAX_MS : (int)left;
}

static size_t sso_read_request(int fd, char *buf, size_t cap) {
    uint64_t deadline_ms = http_now_ms() + SSO_REQUEST_MS;
    size_t len = 0;
    while (len + 1u < cap && sso_remaining_ms(deadline_ms) > 0) {
        PlatPollFd pfd = plat_pollfd(fd, POLLIN);
        if (plat_poll(&pfd, 1, sso_remaining_ms(deadline_ms)) <= 0) {
            return 0;
        }
        ssize_t n = plat_recv(fd, buf + len, cap - 1u - len);
        bool should_retry = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
        if (should_retry) {
            continue;
        }
        if (n <= 0) {
            return 0;
        }
        len += (size_t)n;
        buf[len] = '\0';
        if (strstr(buf, "\r\n\r\n") != NULL) {
            return len;
        }
    }
    return 0;
}

static void sso_send_page(int fd, SsoCallbackKind kind) {
    const char *status = (kind == SSO_CALLBACK_OTHER) ? "404 Not Found" : "200 OK";
    const char *text = "Nothing to see here.";
    if (kind == SSO_CALLBACK_CODE) {
        text = "You can close this tab and go back to Clack.";
    } else if (kind == SSO_CALLBACK_REFUSED) {
        text = "Sign-in was refused. You can close this tab and go back to Clack.";
    }
    char body[512];
    int body_len = snprintf(body, sizeof(body),
                            "<!DOCTYPE html><html lang=\"en\"><meta charset=\"utf-8\"><title>Clack</title>"
                            "<body><h1>Clack</h1><p>%s</p></body></html>",
                            text);
    char reply[1024];
    int len = snprintf(reply, sizeof(reply),
                       "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
                       "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n"
                       "Content-Security-Policy: default-src 'none'\r\nConnection: close\r\n\r\n%s",
                       status, body_len, body);
    if (len > 0 && (size_t)len < sizeof(reply)) {
        (void)plat_send(fd, reply, (size_t)len);
    }
}

static SsoCallbackKind sso_serve_one(int listen_fd, const char *state, char out_code[SSO_MAX_CODE_BYTES + 1]) {
    int fd = plat_accept(listen_fd, NULL, NULL);
    if (fd < 0) {
        return SSO_CALLBACK_OTHER;
    }
    SsoCallbackKind kind = SSO_CALLBACK_OTHER;
    char request[SSO_MAX_REQUEST_BYTES] = {0};
    size_t len = plat_socket_set_nonblocking(fd) ? sso_read_request(fd, request, sizeof(request)) : 0;
    if (len > 0) {
        kind = sso_callback_parse(str_make(request, len), state, out_code);
        sso_send_page(fd, kind);
    }
    crypto_wipe(request, sizeof(request));
    plat_socket_close(fd);
    return kind;
}

ErrCode sso_listener_wait(int listen_fd, int wake_fd, uint64_t deadline_ms, const char *state,
                          char out_code[SSO_MAX_CODE_BYTES + 1]) {
    while (sso_remaining_ms(deadline_ms) > 0) {
        PlatPollFd fds[2] = {plat_pollfd(listen_fd, POLLIN), plat_pollfd(wake_fd, POLLIN)};
        int ready = plat_poll(fds, 2, sso_remaining_ms(deadline_ms));
        if (ready < 0 && errno != EINTR) {
            return ERR_NET;
        }
        if (ready <= 0) {
            continue;
        }
        if (fds[1].revents != 0) {
            return ERR_PEER_CLOSED;
        }
        SsoCallbackKind kind = sso_serve_one(listen_fd, state, out_code);
        if (kind != SSO_CALLBACK_OTHER) {
            return (kind == SSO_CALLBACK_CODE) ? ERR_OK : ERR_FORBIDDEN;
        }
    }
    return ERR_TIMEOUT;
}
