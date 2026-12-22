#include "ops/hub_metrics.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>

#include "core/compat.h"
#include "hub/version.h"

const uint64_t HUB_FANOUT_BUCKET_US[HUB_FANOUT_BUCKETS] = {
    50u, 100u, 250u, 500u, 1000u, 2500u, 5000u, 10000u, 25000u, 50000u, 100000u, 250000u,
};

void hub_metrics_observe_fanout(HubMetrics *metrics, uint64_t micros) {
    if (metrics == NULL) {
        return;
    }
    metrics->fanout_count++;
    metrics->fanout_sum_us += micros;
    for (size_t i = 0; i < HUB_FANOUT_BUCKETS; i++) {
        if (micros <= HUB_FANOUT_BUCKET_US[i]) {
            metrics->fanout_bucket_counts[i]++;
            return;
        }
    }
    metrics->fanout_overflow_count++;
}

typedef struct {
    char *out;
    size_t cap;
    size_t len;
    bool has_overflowed;
} TextWriter;

CLACK_PRINTF(2, 3)
static void tw_printf(TextWriter *w, const char *fmt, ...) {
    if (w->has_overflowed) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(w->out + w->len, w->cap - w->len, fmt, args);
    va_end(args);
    if (n < 0 || (size_t)n >= w->cap - w->len) {
        w->has_overflowed = true;
        return;
    }
    w->len += (size_t)n;
}

static void tw_metric(TextWriter *w, const char *name, const char *type, const char *help, uint64_t value) {
    tw_printf(w, "# HELP %s %s\n# TYPE %s %s\n%s %" PRIu64 "\n", name, help, name, type, name, value);
}

static void tw_label_escaped(TextWriter *w, const char *text) {
    for (const char *p = text; *p != '\0'; p++) {
        if (*p == '\\' || *p == '"') {
            tw_printf(w, "\\%c", *p);
        } else if (*p == '\n') {
            tw_printf(w, "\\n");
        } else if ((unsigned char)*p >= 0x20u && (unsigned char)*p != 0x7Fu) {
            tw_printf(w, "%c", *p);
        }
    }
}

static void hub_metrics_render_fed_peers(TextWriter *w, const HubGauges *g) {
    if (g->fed_peer_count == 0) {
        return;
    }
    uint32_t count = (g->fed_peer_count <= HUB_METRICS_MAX_FED_PEERS) ? g->fed_peer_count : HUB_METRICS_MAX_FED_PEERS;
    tw_printf(w, "# HELP clack_federation_peer_up 1 when the federation link to the peer hub is active.\n"
                 "# TYPE clack_federation_peer_up gauge\n");
    for (uint32_t i = 0; i < count; i++) {
        tw_printf(w, "clack_federation_peer_up{peer=\"");
        tw_label_escaped(w, g->fed_peers[i].label);
        tw_printf(w, "\"} %u\n", g->fed_peers[i].is_up ? 1u : 0u);
    }
}

static void hub_metrics_render_histogram(TextWriter *w, const HubMetrics *m) {
    static const char name[] = "clack_fanout_latency_seconds";
    tw_printf(w, "# HELP %s Time to encrypt and queue one message for every synced member.\n", name);
    tw_printf(w, "# TYPE %s histogram\n", name);
    uint64_t cumulative = 0;
    for (size_t i = 0; i < HUB_FANOUT_BUCKETS; i++) {
        cumulative += m->fanout_bucket_counts[i];
        uint64_t us = HUB_FANOUT_BUCKET_US[i];
        tw_printf(w, "%s_bucket{le=\"%" PRIu64 ".%06" PRIu64 "\"} %" PRIu64 "\n", name, us / 1000000u,
                  us % 1000000u, cumulative);
    }
    tw_printf(w, "%s_bucket{le=\"+Inf\"} %" PRIu64 "\n", name, m->fanout_count);
    tw_printf(w, "%s_sum %" PRIu64 ".%06" PRIu64 "\n", name, m->fanout_sum_us / 1000000u,
              m->fanout_sum_us % 1000000u);
    tw_printf(w, "%s_count %" PRIu64 "\n", name, m->fanout_count);
}

static void hub_metrics_render_gauges(TextWriter *w, const HubGauges *gauges) {
    tw_metric(w, "clack_up", "gauge", "1 when the database and segment log are healthy.",
              (gauges->is_db_healthy && gauges->is_segment_log_healthy) ? 1u : 0u);
    tw_metric(w, "clack_process_uptime_seconds", "gauge", "Seconds since the hub process started.",
              gauges->uptime_seconds);
    tw_metric(w, "clack_process_resident_memory_bytes", "gauge",
              "Resident memory (RSS) of the hub process in bytes.", gauges->resident_memory_bytes);
    tw_metric(w, "clack_connections_active", "gauge", "Open client connections (chat and data).",
              gauges->connections_active);
    tw_metric(w, "clack_users_online", "gauge", "Users with at least one chat connection.", gauges->users_online);
    tw_metric(w, "clack_users_total", "gauge", "Registered accounts.", gauges->users_total);
    tw_metric(w, "clack_channels_total", "gauge", "Channels and direct-message conversations.",
              gauges->channels_total);
    tw_metric(w, "clack_huddles_active", "gauge", "Active group huddles.", gauges->huddles_active);
    tw_metric(w, "clack_messages_total", "gauge", "Records in the segment log.", gauges->segment_records);
    tw_metric(w, "clack_segment_bytes", "gauge", "Bytes in the segment log.", gauges->segment_bytes);
    tw_metric(w, "clack_blob_files", "gauge", "Stored attachment blobs.", gauges->blob_files);
    tw_metric(w, "clack_blob_bytes", "gauge", "Bytes of stored attachment blobs.", gauges->blob_bytes);
    tw_metric(w, "clack_sqlite_wal_bytes", "gauge", "Size of the SQLite write-ahead log file in bytes.",
              gauges->sqlite_wal_bytes);
    tw_metric(w, "clack_last_backup_timestamp_seconds", "gauge",
              "Unix timestamp of the last verified backup (0 when none recorded).", gauges->last_backup_unix);
    tw_metric(w, "clack_tls_enabled", "gauge", "1 when clients connect over native TLS 1.3.",
              gauges->is_tls ? 1u : 0u);
    tw_metric(w, "clack_tls_cert_expiry_timestamp_seconds", "gauge",
              "Unix timestamp when the active TLS leaf certificate expires (0 when TLS is off).",
              gauges->tls_cert_expiry_unix);
}

static void hub_metrics_render_counters(TextWriter *w, const HubMetrics *metrics) {
    tw_metric(w, "clack_connections_accepted_total", "counter", "Accepted TCP connections.",
              metrics->connections_accepted_total);
    tw_metric(w, "clack_tls_handshake_failures_total", "counter", "Connections dropped during TLS setup.",
              metrics->tls_handshake_failures_total);
    tw_metric(w, "clack_registrations_total", "counter", "Accounts created.", metrics->registrations_total);
    tw_metric(w, "clack_invites_redeemed_total", "counter", "Invite codes spent on registration.",
              metrics->invites_redeemed_total);
    tw_metric(w, "clack_auth_refusals_total", "counter", "Refused sign-ins and registrations.",
              metrics->auth_refusals_total);
    tw_metric(w, "clack_messages_stored_total", "counter", "Messages stored since start.",
              metrics->messages_stored_total);
    tw_metric(w, "clack_config_reloads_total", "counter", "Successful live configuration reloads.",
              metrics->config_reloads_total);
    tw_metric(w, "clack_udp_relay_packets_total", "counter", "UDP call and huddle media packets forwarded.",
              metrics->udp_relay_packets_total);
    tw_metric(w, "clack_udp_relay_drops_total", "counter",
              "UDP call and huddle relay packets dropped (rate limit, unknown token, or send failure).",
              metrics->udp_relay_drops_total);
}

ErrCode hub_metrics_render(const HubMetrics *metrics, const HubGauges *gauges, char *out, size_t cap,
                           size_t *out_len) {
    if (metrics == NULL || gauges == NULL || out == NULL || out_len == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    TextWriter w = {.out = out, .cap = cap, .len = 0, .has_overflowed = false};
    out[0] = '\0';
    hub_metrics_render_gauges(&w, gauges);
    hub_metrics_render_counters(&w, metrics);
    hub_metrics_render_fed_peers(&w, gauges);
    hub_metrics_render_histogram(&w, metrics);
    if (w.has_overflowed) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.len;
    return ERR_OK;
}

ErrCode hub_health_render(const HubGauges *gauges, char *out, size_t cap, size_t *out_len) {
    if (gauges == NULL || out == NULL || out_len == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    bool is_ok = gauges->is_db_healthy && gauges->is_segment_log_healthy;
    int n = snprintf(out, cap,
                     "{\"status\":\"%s\",\"db\":\"%s\",\"segment_log\":\"%s\",\"connections\":%u,"
                     "\"uptime_seconds\":%" PRIu64 ",\"version\":\"%s\"}\n",
                     is_ok ? "ok" : "unhealthy", gauges->is_db_healthy ? "ok" : "error",
                     gauges->is_segment_log_healthy ? "ok" : "error", (unsigned)gauges->connections_active,
                     gauges->uptime_seconds, CLACK_SERVER_VERSION);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = (size_t)n;
    return ERR_OK;
}
