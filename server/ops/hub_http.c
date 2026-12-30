#include "ops/hub_http.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "net/link.h"

#define HUB_HTTP_BACKLOG 16

static void hub_http_conn_close(HubHttpConn *c) {
    plat_socket_close(c->fd);
    c->fd = -1;
    if (c->request != NULL && c->request_len > 0) {
        crypto_wipe(c->request, c->request_len);
    }
    c->request_len = 0;
    c->is_responding = false;
    c->response_len = 0;
    c->response_sent = 0;
}

ErrCode hub_http_open(HubHttpListener *l, const HubHttpSpec *spec) {
    l->spec = *spec;
    l->fd = -1;
    l->conns = calloc(spec->max_conns, sizeof(*l->conns));
    if (l->conns == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    for (uint32_t i = 0; i < spec->max_conns; i++) {
        l->conns[i].fd = -1;
        l->conns[i].request_cap = spec->request_cap;
    }
    for (uint32_t i = 0; i < spec->max_conns; i++) {
        l->conns[i].request = malloc(spec->request_cap);
        if (l->conns[i].request == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
    }
    const char *host = (spec->host != NULL && spec->host[0] != '\0') ? spec->host : "127.0.0.1";
    return hub_open_tcp_listener(host, spec->port, HUB_HTTP_BACKLOG, &l->fd, &l->port);
}

void hub_http_close(HubHttpListener *l) {
    if (l->conns != NULL) {
        for (uint32_t i = 0; i < l->spec.max_conns; i++) {
            hub_http_conn_close(&l->conns[i]);
            free(l->conns[i].request);
            l->conns[i].request = NULL;
        }
        free(l->conns);
        l->conns = NULL;
    }
    plat_socket_close(l->fd);
    l->fd = -1;
}

size_t hub_http_poll_fds(const HubHttpListener *l, PlatPollFd *fds) {
    if (l->fd < 0) {
        return 0;
    }
    size_t count = 0;
    fds[count++] = plat_pollfd(l->fd, POLLIN);
    for (uint32_t i = 0; i < l->spec.max_conns; i++) {
        const HubHttpConn *c = &l->conns[i];
        if (c->fd >= 0) {
            fds[count++] = plat_pollfd(c->fd, c->is_responding ? POLLOUT : POLLIN);
        }
    }
    return count;
}

int64_t hub_http_next_deadline(const HubHttpListener *l) {
    int64_t next = INT64_MAX;
    if (l->fd < 0 || l->conns == NULL) {
        return next;
    }
    for (uint32_t i = 0; i < l->spec.max_conns; i++) {
        const HubHttpConn *c = &l->conns[i];
        if (c->fd >= 0 && c->deadline_ms < next) {
            next = c->deadline_ms;
        }
    }
    return next;
}

static HubHttpConn *hub_http_free_slot(HubHttpListener *l) {
    for (uint32_t i = 0; i < l->spec.max_conns; i++) {
        if (l->conns[i].fd < 0) {
            return &l->conns[i];
        }
    }
    return NULL;
}

static void hub_http_accept(HubHttpListener *l, int64_t now_ms) {
    for (uint32_t tries = 0; tries < l->spec.max_conns; tries++) {
        int fd = plat_accept(l->fd, NULL, NULL);
        if (fd < 0) {
            return;
        }
        HubHttpConn *slot = hub_http_free_slot(l);
        if (slot == NULL || link_configure_socket(fd) != ERR_OK) {
            plat_socket_close(fd);
            continue;
        }
        hub_http_conn_close(slot);
        slot->fd = fd;
        slot->deadline_ms = now_ms + l->spec.timeout_ms;
    }
}

void hub_http_respond(HubHttpConn *c, int status, const char *reason, const char *content_type,
                       const char *body, size_t body_len) {
    int n = snprintf(c->response, sizeof(c->response),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                     status, reason, content_type, body_len);
    if (n < 0 || (size_t)n + body_len > sizeof(c->response)) {
        hub_http_conn_close(c);
        return;
    }
    memcpy(c->response + n, body, body_len);
    c->response_len = (size_t)n + body_len;
    c->response_sent = 0;
    c->is_responding = true;
}

void hub_http_redirect(HubHttpConn *c, const char *location) {
    if (str_has_control_chars(str_from_cstr(location), false)) {
        hub_http_conn_close(c);
        return;
    }
    int n = snprintf(c->response, sizeof(c->response),
                     "HTTP/1.1 303 See Other\r\nLocation: %s\r\nContent-Length: 0\r\n"
                     "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n",
                     location);
    if (n < 0 || (size_t)n >= sizeof(c->response)) {
        hub_http_conn_close(c);
        return;
    }
    c->response_len = (size_t)n;
    c->response_sent = 0;
    c->is_responding = true;
}

void hub_http_respond_text(HubHttpConn *c, int status, const char *reason, const char *text) {
    hub_http_respond(c, status, reason, "text/plain; charset=utf-8", text, strlen(text));
}

size_t hub_http_header_end(const HubHttpConn *c) {
    for (size_t i = 0; i + 3u < c->request_len; i++) {
        if (memcmp(&c->request[i], "\r\n\r\n", 4) == 0) {
            return i + 4u;
        }
    }
    return 0;
}

bool hub_http_has_prefix(StrSlice s, const char *prefix) {
    size_t n = strlen(prefix);
    if (s.len < n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char a = s.ptr[i];
        char b = prefix[i];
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

StrSlice hub_http_header(StrSlice headers, const char *name) {
    size_t pos = 0;
    while (pos < headers.len) {
        size_t end = pos;
        while (end < headers.len && headers.ptr[end] != '\n') {
            end++;
        }
        StrSlice line = str_make(headers.ptr + pos, end - pos);
        if (hub_http_has_prefix(line, name)) {
            size_t v = strlen(name);
            while (v < line.len && line.ptr[v] == ' ') {
                v++;
            }
            size_t vend = line.len;
            while (vend > v && (line.ptr[vend - 1u] == '\r' || line.ptr[vend - 1u] == ' ')) {
                vend--;
            }
            return str_make(line.ptr + v, vend - v);
        }
        pos = end + 1u;
    }
    return str_make("", 0);
}

bool hub_http_parse_size(StrSlice text, size_t max, size_t *out) {
    if (text.len == 0 || text.len > 7u) {
        return false;
    }
    size_t v = 0;
    for (size_t i = 0; i < text.len; i++) {
        if (text.ptr[i] < '0' || text.ptr[i] > '9') {
            return false;
        }
        v = v * 10u + (size_t)(text.ptr[i] - '0');
    }
    if (v > max) {
        return false;
    }
    *out = v;
    return true;
}

bool hub_http_request_complete(const HubHttpConn *c) {
    size_t head = hub_http_header_end(c);
    if (head == 0) {
        return false;
    }
    size_t body_len = 0;
    StrSlice length = hub_http_header(str_make(c->request, head), "content-length:");
    if (length.len == 0) {
        return true;
    }
    if (!hub_http_parse_size(length, c->request_cap - head, &body_len)) {
        return true;
    }
    return c->request_len >= head + body_len;
}

static void hub_http_on_readable(Hub *hub, HubHttpListener *l, HubHttpConn *c) {
    size_t room = c->request_cap - c->request_len;
    ssize_t n = plat_recv(c->fd, c->request + c->request_len, room);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
        hub_http_conn_close(c);
        return;
    }
    if (n < 0) {
        return;
    }
    c->request_len += (size_t)n;
    if (l->spec.is_complete(c)) {
        l->spec.route(hub, c);
    } else if (c->request_len == c->request_cap) {
        hub_http_respond_text(c, 431, "Request Header Fields Too Large", "request too large\n");
    }
}

static void hub_http_on_writable(HubHttpConn *c) {
    while (c->response_sent < c->response_len) {
        ssize_t n = plat_send(c->fd, c->response + c->response_sent, c->response_len - c->response_sent);
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                hub_http_conn_close(c);
            }
            return;
        }
        c->response_sent += (size_t)n;
    }
    hub_http_conn_close(c);
}

static HubHttpConn *hub_http_find(HubHttpListener *l, const PlatPollFd *entry) {
    for (uint32_t i = 0; i < l->spec.max_conns; i++) {
        if (plat_pollfd_is(entry, l->conns[i].fd)) {
            return &l->conns[i];
        }
    }
    return NULL;
}

void hub_http_on_poll(Hub *hub, HubHttpListener *l, const PlatPollFd *fds, size_t count, int64_t now_ms) {
    if (l->fd < 0 || count == 0) {
        return;
    }
    for (size_t i = 1; i < count; i++) {
        HubHttpConn *c = hub_http_find(l, &fds[i]);
        if (c == NULL || fds[i].revents == 0) {
            continue;
        }
        if ((fds[i].revents & (POLLERR | POLLNVAL)) != 0) {
            hub_http_conn_close(c);
        } else if (c->is_responding && (fds[i].revents & POLLOUT) != 0) {
            hub_http_on_writable(c);
        } else if (!c->is_responding && (fds[i].revents & (POLLIN | POLLHUP)) != 0) {
            hub_http_on_readable(hub, l, c);
        }
    }
    for (uint32_t i = 0; i < l->spec.max_conns; i++) {
        if (l->conns[i].fd >= 0 && now_ms >= l->conns[i].deadline_ms) {
            hub_http_conn_close(&l->conns[i]);
        }
    }
    if ((fds[0].revents & POLLIN) != 0) {
        hub_http_accept(l, now_ms);
    }
}
