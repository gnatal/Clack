#ifndef CLACK_SERVER_HUB_STATUS_H
#define CLACK_SERVER_HUB_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define HUB_STATUS_MAX_BUCKETS   24u
#define HUB_STATUS_MAX_FED_PEERS 8u
#define HUB_STATUS_STR_MAX       32u

typedef struct {
    double le_seconds;
    uint64_t count;
    bool is_inf;
} HubStatusBucket;

typedef struct {
    char label[HUB_STATUS_STR_MAX];
    bool is_up;
} HubStatusFedPeer;

typedef struct {
    bool is_healthy;
    bool has_healthz;
    char status_text[HUB_STATUS_STR_MAX];
    char db_status[HUB_STATUS_STR_MAX];
    char seglog_status[HUB_STATUS_STR_MAX];
    char version[HUB_STATUS_STR_MAX];
    uint64_t up;
    uint64_t uptime_seconds;
    uint64_t rss_bytes;
    uint64_t connections_active;
    uint64_t users_online;
    uint64_t users_total;
    uint64_t channels_total;
    uint64_t huddles_active;
    uint64_t messages_total;
    uint64_t messages_stored_total;
    uint64_t segment_bytes;
    uint64_t blob_files;
    uint64_t blob_bytes;
    uint64_t sqlite_wal_bytes;
    uint64_t last_backup_unix;
    uint64_t tls_enabled;
    uint64_t tls_cert_expiry_unix;
    uint64_t auth_refusals_total;
    uint64_t tls_handshake_failures_total;
    uint64_t udp_relay_packets_total;
    uint64_t udp_relay_drops_total;
    uint64_t fanout_count;
    uint32_t fanout_bucket_count;
    HubStatusBucket fanout_buckets[HUB_STATUS_MAX_BUCKETS];
    uint32_t fed_peer_count;
    HubStatusFedPeer fed_peers[HUB_STATUS_MAX_FED_PEERS];
} HubStatusSummary;

void hub_status_parse_healthz(StrSlice json, HubStatusSummary *summary);
void hub_status_parse_metrics(StrSlice text, HubStatusSummary *summary);
double hub_status_quantile_ms(const HubStatusSummary *summary, double q, bool *out_has_value);
ErrCode hub_status_format(const HubStatusSummary *summary, int64_t now_unix, char *out, size_t cap,
                          size_t *out_len);
ErrCode hub_status_fetch(const char *host, uint16_t port, HubStatusSummary *out_summary, int *out_http_status);

#endif
