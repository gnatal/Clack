// Admin HTTP listener (Part 13): GET /healthz and GET /metrics for container
// health checks and Prometheus. It is deliberately tiny and hostile-input
// safe:
//   * at most HUB_ADMIN_MAX_CONNS connections, each with fixed buffers (no
//     allocation per request);
//   * the request (line + headers) must fit HUB_ADMIN_REQUEST_BYTES and the
//     whole exchange must finish within HUB_ADMIN_TIMEOUT_MS (no slowloris);
//   * only two exact paths answer (plus, with a token configured, the
//     authenticated SCIM 2.0 API in hub_scim.c); nothing echoes request bytes;
//   * it binds 127.0.0.1 unless the operator chooses otherwise, and serves
//     counts only (no names, no message data, no keys).

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "hub_internal.h"
#include "platform/plat_net.h"

#define HUB_ADMIN_BACKLOG 16

ErrCode hub_admin_open(Hub *hub) {
    hub->admin_fd = -1;
    if (!hub->config.has_admin_listener) {
        return ERR_OK;
    }
    hub->admin_conns = calloc(HUB_ADMIN_MAX_CONNS, sizeof(HubAdminConn));
    if (hub->admin_conns == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    for (uint32_t i = 0; i < HUB_ADMIN_MAX_CONNS; i++) {
        hub->admin_conns[i].fd = -1;
    }
    const char *host = (hub->config.admin_host != NULL && hub->config.admin_host[0] != '\0')
                           ? hub->config.admin_host
                           : "127.0.0.1";
    ErrCode err = hub_open_tcp_listener(host, hub->config.admin_port, HUB_ADMIN_BACKLOG, &hub->admin_fd,
                                        &hub->admin_port);
    if (err == ERR_OK) {
        LOG_INFO("admin listener (/healthz, /metrics) on %s port %u", host, (unsigned)hub->admin_port);
    }
    return err;
}

static void hub_admin_conn_close(HubAdminConn *c) {
    plat_socket_close(c->fd);
    c->fd = -1;
    c->request_len = 0;
    c->is_responding = false;
    c->response_len = 0;
    c->response_sent = 0;
}

void hub_admin_close(Hub *hub) {
    if (hub->admin_conns != NULL) {
        for (uint32_t i = 0; i < HUB_ADMIN_MAX_CONNS; i++) {
            hub_admin_conn_close(&hub->admin_conns[i]);
        }
        free(hub->admin_conns);
        hub->admin_conns = NULL;
    }
    plat_socket_close(hub->admin_fd);
    hub->admin_fd = -1;
}

size_t hub_admin_poll_fds(const Hub *hub, PlatPollFd *fds) {
    if (hub->admin_fd < 0) {
        return 0;
    }
    size_t count = 0;
    fds[count++] = plat_pollfd(hub->admin_fd, POLLIN);
    for (uint32_t i = 0; i < HUB_ADMIN_MAX_CONNS; i++) {
        const HubAdminConn *c = &hub->admin_conns[i];
        if (c->fd >= 0) {
            fds[count++] = plat_pollfd(c->fd, c->is_responding ? POLLOUT : POLLIN);
        }
    }
    return count;
}

int64_t hub_admin_next_deadline(const Hub *hub) {
    int64_t next = INT64_MAX;
    if (hub->admin_conns == NULL) {
        return next;
    }
    for (uint32_t i = 0; i < HUB_ADMIN_MAX_CONNS; i++) {
        const HubAdminConn *c = &hub->admin_conns[i];
        if (c->fd >= 0 && c->deadline_ms < next) {
            next = c->deadline_ms;
        }
    }
    return next;
}

static void hub_admin_accept(Hub *hub, int64_t now_ms) {
    for (uint32_t tries = 0; tries < HUB_ADMIN_MAX_CONNS; tries++) {
        int fd = plat_accept(hub->admin_fd, NULL, NULL);
        if (fd < 0) {
            return;
        }
        HubAdminConn *slot = NULL;
        for (uint32_t i = 0; i < HUB_ADMIN_MAX_CONNS && slot == NULL; i++) {
            if (hub->admin_conns[i].fd < 0) {
                slot = &hub->admin_conns[i];
            }
        }
        if (slot == NULL || link_configure_socket(fd) != ERR_OK) {
            plat_socket_close(fd);  // Full: the scraper retries; we never queue unbounded work.
            continue;
        }
        hub_admin_conn_close(slot);
        slot->fd = fd;
        slot->deadline_ms = now_ms + HUB_ADMIN_TIMEOUT_MS;
    }
}

// Status line + headers + body into the connection's fixed response buffer.
void hub_admin_respond(HubAdminConn *c, int status, const char *reason, const char *content_type,
                       const char *body, size_t body_len) {
    int n = snprintf(c->response, sizeof(c->response),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                     status, reason, content_type, body_len);
    if (n < 0 || (size_t)n + body_len > sizeof(c->response)) {
        hub_admin_conn_close(c);
        return;
    }
    memcpy(c->response + n, body, body_len);
    c->response_len = (size_t)n + body_len;
    c->response_sent = 0;
    c->is_responding = true;
}

void hub_admin_respond_text(HubAdminConn *c, int status, const char *reason, const char *text) {
    hub_admin_respond(c, status, reason, "text/plain; charset=utf-8", text, strlen(text));
}

// "GET <path> HTTP/1.x" exactly; anything else is refused without echoing it.
static void hub_admin_route(Hub *hub, HubAdminConn *c) {
    if (hub_scim_is_request(c)) {
        hub_scim_route(hub, c);  // Part 21: authenticated provisioning.
        return;
    }
    static const char health_line[] = "GET /healthz HTTP/1.";
    static const char metrics_line[] = "GET /metrics HTTP/1.";
    bool is_health = c->request_len > sizeof(health_line) &&
                     memcmp(c->request, health_line, sizeof(health_line) - 1u) == 0;
    bool is_metrics = c->request_len > sizeof(metrics_line) &&
                      memcmp(c->request, metrics_line, sizeof(metrics_line) - 1u) == 0;
    if (!is_health && !is_metrics) {
        bool is_get = c->request_len >= 4 && memcmp(c->request, "GET ", 4) == 0;
        if (is_get) {
            hub_admin_respond_text(c, 404, "Not Found", "not found\n");
        } else {
            hub_admin_respond_text(c, 405, "Method Not Allowed", "method not allowed\n");
        }
        return;
    }
    HubGauges gauges = {0};
    hub_collect_gauges(hub, &gauges);
    char body[HUB_ADMIN_RESPONSE_BYTES - 256u];
    size_t body_len = 0;
    if (is_health) {
        bool is_ok = gauges.is_db_healthy && gauges.is_segment_log_healthy;
        if (hub_health_render(&gauges, body, sizeof(body), &body_len) == ERR_OK) {
            hub_admin_respond(c, is_ok ? 200 : 503, is_ok ? "OK" : "Service Unavailable", "application/json",
                              body, body_len);
            return;
        }
    } else if (hub_metrics_render(&hub->metrics, &gauges, body, sizeof(body), &body_len) == ERR_OK) {
        hub_admin_respond(c, 200, "OK", "text/plain; version=0.0.4; charset=utf-8", body, body_len);
        return;
    }
    hub_admin_respond_text(c, 500, "Internal Server Error", "error\n");
}

static bool hub_admin_request_complete(const HubAdminConn *c) {
    for (size_t i = 0; i + 1u < c->request_len; i++) {
        if (c->request[i] == '\n' && c->request[i + 1u] == '\n') {
            return true;
        }
        if (i + 3u < c->request_len && memcmp(&c->request[i], "\r\n\r\n", 4) == 0) {
            return true;
        }
    }
    return false;
}

static void hub_admin_on_readable(Hub *hub, HubAdminConn *c) {
    size_t room = sizeof(c->request) - c->request_len;
    if (room == 0) {
        hub_admin_respond_text(c, 431, "Request Header Fields Too Large", "request too large\n");
        return;
    }
    ssize_t n = plat_recv(c->fd, c->request + c->request_len, room);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
        hub_admin_conn_close(c);
        return;
    }
    if (n < 0) {
        return;
    }
    c->request_len += (size_t)n;
    bool is_complete = hub_scim_is_request(c) ? hub_scim_request_complete(c) : hub_admin_request_complete(c);
    if (is_complete) {
        hub_admin_route(hub, c);
    } else if (c->request_len == sizeof(c->request)) {
        hub_admin_respond_text(c, 431, "Request Header Fields Too Large", "request too large\n");
    }
}

static void hub_admin_on_writable(HubAdminConn *c) {
    while (c->response_sent < c->response_len) {
        ssize_t n = plat_send(c->fd, c->response + c->response_sent, c->response_len - c->response_sent);
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                hub_admin_conn_close(c);
            }
            return;
        }
        c->response_sent += (size_t)n;
    }
    hub_admin_conn_close(c);  // Connection: close.
}

static HubAdminConn *hub_admin_find(Hub *hub, const PlatPollFd *entry) {
    for (uint32_t i = 0; i < HUB_ADMIN_MAX_CONNS; i++) {
        if (plat_pollfd_is(entry, hub->admin_conns[i].fd)) {
            return &hub->admin_conns[i];
        }
    }
    return NULL;
}

void hub_admin_on_poll(Hub *hub, const PlatPollFd *fds, size_t count, int64_t now_ms) {
    if (hub->admin_fd < 0 || count == 0) {
        return;
    }
    for (size_t i = 1; i < count; i++) {
        HubAdminConn *c = hub_admin_find(hub, &fds[i]);
        if (c == NULL || fds[i].revents == 0) {
            continue;
        }
        if ((fds[i].revents & (POLLERR | POLLNVAL)) != 0) {
            hub_admin_conn_close(c);
        } else if (c->is_responding && (fds[i].revents & POLLOUT) != 0) {
            hub_admin_on_writable(c);
        } else if (!c->is_responding && (fds[i].revents & (POLLIN | POLLHUP)) != 0) {
            hub_admin_on_readable(hub, c);
        }
    }
    for (uint32_t i = 0; i < HUB_ADMIN_MAX_CONNS; i++) {
        if (hub->admin_conns[i].fd >= 0 && now_ms >= hub->admin_conns[i].deadline_ms) {
            hub_admin_conn_close(&hub->admin_conns[i]);  // Too slow: dropped.
        }
    }
    if ((fds[0].revents & POLLIN) != 0) {
        hub_admin_accept(hub, now_ms);
    }
}
