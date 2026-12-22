#ifndef CLACK_SERVER_OPS_OPS_STATE_H
#define CLACK_SERVER_OPS_OPS_STATE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hub/hub_limits.h"
#include "ops/hub_metrics.h"

#define HUB_MAINTENANCE_INTERVAL_MS 60000ll
#define HUB_ADMIN_REQUEST_BYTES    8192u
#define HUB_ADMIN_TIMEOUT_MS       3000ll

typedef struct {
    int fd;
    int64_t deadline_ms;
    size_t request_len;
    char request[HUB_ADMIN_REQUEST_BYTES];
    bool is_responding;
    size_t response_len;
    size_t response_sent;
    char response[HUB_ADMIN_RESPONSE_BYTES];
} HubAdminConn;

typedef struct {
    int64_t tls_cert_mtime_s;
    int64_t tls_key_mtime_s;
    int64_t next_maintenance_ms;
    atomic_bool should_reload;
    int admin_fd;
    uint16_t admin_port;
    HubAdminConn *admin_conns;
    HubMetrics metrics;
} HubOpsState;

#endif
