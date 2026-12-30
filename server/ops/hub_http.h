#ifndef CLACK_SERVER_OPS_HUB_HTTP_H
#define CLACK_SERVER_OPS_HUB_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "hub/hub_limits.h"
#include "platform/plat_net.h"

typedef struct {
    int fd;
    int64_t deadline_ms;
    char *request;
    size_t request_cap;
    size_t request_len;
    bool is_responding;
    size_t response_len;
    size_t response_sent;
    char response[HUB_ADMIN_RESPONSE_BYTES];
} HubHttpConn;

typedef bool (*HubHttpCompleteFn)(const HubHttpConn *conn);
typedef void (*HubHttpRouteFn)(Hub *hub, HubHttpConn *conn);

typedef struct {
    const char *host;
    uint16_t port;
    uint32_t max_conns;
    size_t request_cap;
    int64_t timeout_ms;
    HubHttpCompleteFn is_complete;
    HubHttpRouteFn route;
} HubHttpSpec;

typedef struct {
    HubHttpSpec spec;
    int fd;
    uint16_t port;
    HubHttpConn *conns;
} HubHttpListener;

ErrCode hub_http_open(HubHttpListener *listener, const HubHttpSpec *spec);
void hub_http_close(HubHttpListener *listener);
size_t hub_http_poll_fds(const HubHttpListener *listener, PlatPollFd *fds);
void hub_http_on_poll(Hub *hub, HubHttpListener *listener, const PlatPollFd *fds, size_t count, int64_t now_ms);
int64_t hub_http_next_deadline(const HubHttpListener *listener);

void hub_http_respond(HubHttpConn *conn, int status, const char *reason, const char *content_type, const char *body,
                      size_t body_len);
void hub_http_redirect(HubHttpConn *conn, const char *location);
void hub_http_respond_text(HubHttpConn *conn, int status, const char *reason, const char *text);

size_t hub_http_header_end(const HubHttpConn *conn);
bool hub_http_has_prefix(StrSlice text, const char *prefix);
StrSlice hub_http_header(StrSlice headers, const char *name);
bool hub_http_parse_size(StrSlice text, size_t max, size_t *out);
bool hub_http_request_complete(const HubHttpConn *conn);

#endif
