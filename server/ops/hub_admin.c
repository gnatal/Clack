#include <string.h>

#include "core/log.h"
#include "hub/hub_ctx.h"
#include "ops/hub_http.h"
#include "ops/ops_api.h"
#include "enterprise/admin_api.h"

static void hub_admin_route(Hub *hub, HubHttpConn *c) {
    if (hub_scim_is_request(c)) {
        hub_scim_route(hub, c);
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
            hub_http_respond_text(c, 404, "Not Found", "not found\n");
        } else {
            hub_http_respond_text(c, 405, "Method Not Allowed", "method not allowed\n");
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
            hub_http_respond(c, is_ok ? 200 : 503, is_ok ? "OK" : "Service Unavailable", "application/json",
                              body, body_len);
            return;
        }
    } else if (hub_metrics_render(&hub->ops.metrics, &gauges, body, sizeof(body), &body_len) == ERR_OK) {
        hub_http_respond(c, 200, "OK", "text/plain; version=0.0.4; charset=utf-8", body, body_len);
        return;
    }
    hub_http_respond_text(c, 500, "Internal Server Error", "error\n");
}

static bool hub_admin_plain_complete(const HubHttpConn *c) {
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

static bool hub_admin_request_complete(const HubHttpConn *c) {
    return hub_scim_is_request(c) ? hub_http_request_complete(c) : hub_admin_plain_complete(c);
}

ErrCode hub_admin_open(Hub *hub) {
    if (!hub->config.has_admin_listener) {
        return ERR_OK;
    }
    HubHttpSpec spec = {
        .host = hub->config.admin_host,
        .port = hub->config.admin_port,
        .max_conns = HUB_ADMIN_MAX_CONNS,
        .request_cap = HUB_ADMIN_REQUEST_BYTES,
        .timeout_ms = HUB_ADMIN_TIMEOUT_MS,
        .is_complete = hub_admin_request_complete,
        .route = hub_admin_route,
    };
    ErrCode err = hub_http_open(&hub->ops.admin, &spec);
    if (err == ERR_OK) {
        LOG_INFO("admin listener (/healthz, /metrics) on port %u", (unsigned)hub->ops.admin.port);
    }
    return err;
}
