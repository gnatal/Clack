#ifndef CLACK_SERVER_OPS_OPS_STATE_H
#define CLACK_SERVER_OPS_OPS_STATE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hub/hub_limits.h"
#include "ops/hub_http.h"
#include "ops/hub_metrics.h"

#define HUB_MAINTENANCE_INTERVAL_MS 60000ll
#define HUB_ADMIN_REQUEST_BYTES    8192u
#define HUB_ADMIN_TIMEOUT_MS       3000ll

typedef struct {
    int64_t tls_cert_mtime_s;
    int64_t tls_key_mtime_s;
    int64_t next_maintenance_ms;
    atomic_bool should_reload;
    HubHttpListener admin;
    HubMetrics metrics;
} HubOpsState;

#endif
