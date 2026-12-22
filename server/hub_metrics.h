#ifndef CLACK_SERVER_HUB_METRICS_H
#define CLACK_SERVER_HUB_METRICS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define HUB_FANOUT_BUCKETS        12u
#define HUB_METRICS_MAX_FED_PEERS 4u
#define HUB_METRICS_PEER_LABEL_MAX 16u

typedef struct {
    char label[HUB_METRICS_PEER_LABEL_MAX];
    bool is_up;
} HubFedPeerGauge;

typedef struct {
    uint64_t fanout_bucket_counts[HUB_FANOUT_BUCKETS];
    uint64_t fanout_overflow_count;
    uint64_t fanout_count;
    uint64_t fanout_sum_us;
    uint64_t connections_accepted_total;
    uint64_t tls_handshake_failures_total;
    uint64_t registrations_total;
    uint64_t invites_redeemed_total;
    uint64_t auth_refusals_total;
    uint64_t messages_stored_total;
    uint64_t config_reloads_total;
    uint64_t udp_relay_packets_total;
    uint64_t udp_relay_drops_total;
} HubMetrics;

typedef struct {
    uint32_t connections_active;
    uint32_t users_online;
    uint32_t users_total;
    uint32_t channels_total;
    uint64_t segment_records;
    uint64_t segment_bytes;
    uint64_t blob_files;
    uint64_t blob_bytes;
    uint64_t uptime_seconds;
    uint64_t resident_memory_bytes;
    uint64_t tls_cert_expiry_unix;
    uint32_t huddles_active;
    uint64_t sqlite_wal_bytes;
    uint64_t last_backup_unix;
    uint32_t fed_peer_count;
    HubFedPeerGauge fed_peers[HUB_METRICS_MAX_FED_PEERS];
    bool is_tls;
    bool is_db_healthy;
    bool is_segment_log_healthy;
} HubGauges;

extern const uint64_t HUB_FANOUT_BUCKET_US[HUB_FANOUT_BUCKETS];

void hub_metrics_observe_fanout(HubMetrics *metrics, uint64_t micros);
ErrCode hub_metrics_render(const HubMetrics *metrics, const HubGauges *gauges, char *out, size_t cap,
                           size_t *out_len);
ErrCode hub_health_render(const HubGauges *gauges, char *out, size_t cap, size_t *out_len);

#endif
