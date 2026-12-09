#ifndef CLACK_SERVER_HUB_METRICS_H
#define CLACK_SERVER_HUB_METRICS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Operational counters for the admin listener's GET /metrics (Part 13), in
// Prometheus text exposition format. Pure: no I/O, no allocation. Counts and
// sizes only: never user names, message bodies or keys.

#define HUB_FANOUT_BUCKETS 12u

typedef struct {
    // Fan-out latency: time to encrypt and queue one stored message for
    // every synced member connection. Per-bucket (non-cumulative) counts.
    uint64_t fanout_bucket_counts[HUB_FANOUT_BUCKETS];
    uint64_t fanout_overflow_count;  // Above the largest bucket bound.
    uint64_t fanout_count;
    uint64_t fanout_sum_us;
    uint64_t connections_accepted_total;
    uint64_t tls_handshake_failures_total;
    uint64_t registrations_total;
    uint64_t invites_redeemed_total;
    uint64_t auth_refusals_total;
    uint64_t messages_stored_total;  // Since this process started.
    uint64_t config_reloads_total;
} HubMetrics;

// Point-in-time values the hub fills in when a scrape arrives.
typedef struct {
    uint32_t connections_active;
    uint32_t users_online;
    uint32_t users_total;
    uint32_t channels_total;
    uint64_t segment_records;
    uint64_t segment_bytes;
    uint64_t blob_files;
    uint64_t blob_bytes;
    bool is_tls;
    bool is_db_healthy;
    bool is_segment_log_healthy;
} HubGauges;

// Upper bounds of the histogram buckets, in microseconds.
extern const uint64_t HUB_FANOUT_BUCKET_US[HUB_FANOUT_BUCKETS];

void hub_metrics_observe_fanout(HubMetrics *metrics, uint64_t micros);
// Renders the whole exposition into out (always NUL-terminated on success).
ErrCode hub_metrics_render(const HubMetrics *metrics, const HubGauges *gauges, char *out, size_t cap,
                           size_t *out_len);
// The /healthz JSON body. ERR_OK even when unhealthy (the status is in it).
ErrCode hub_health_render(const HubGauges *gauges, char *out, size_t cap, size_t *out_len);

#endif
