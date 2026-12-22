#include <math.h>
#include <stdio.h>
#include <string.h>

#include "core/json.h"
#include "core/log.h"
#include "ops/hub_metrics.h"
#include "ops/hub_status.h"
#include "platform/plat_time.h"
#include "test_util.h"

static void test_metrics_and_status_roundtrip(void) {
    HubMetrics m = {0};
    m.connections_accepted_total = 42u;
    m.tls_handshake_failures_total = 3u;
    m.registrations_total = 12u;
    m.invites_redeemed_total = 8u;
    m.auth_refusals_total = 5u;
    m.messages_stored_total = 150u;
    m.config_reloads_total = 2u;
    m.udp_relay_packets_total = 9001u;
    m.udp_relay_drops_total = 7u;
    for (uint32_t i = 0; i < 80u; i++) {
        hub_metrics_observe_fanout(&m, 400u);
    }
    for (uint32_t i = 0; i < 20u; i++) {
        hub_metrics_observe_fanout(&m, 4000u);
    }

    HubGauges g = {0};
    g.connections_active = 14u;
    g.users_online = 9u;
    g.users_total = 30u;
    g.channels_total = 12u;
    g.huddles_active = 2u;
    g.segment_records = 1200u;
    g.segment_bytes = 5242880u;
    g.blob_files = 18u;
    g.blob_bytes = 10485760u;
    g.uptime_seconds = 90061u;
    g.resident_memory_bytes = 33554432u;
    g.sqlite_wal_bytes = 65536u;
    g.last_backup_unix = 1797800000u;
    g.is_tls = true;
    g.tls_cert_expiry_unix = 1800000000u;
    g.is_db_healthy = true;
    g.is_segment_log_healthy = true;
    g.fed_peer_count = 2u;
    snprintf(g.fed_peers[0].label, sizeof(g.fed_peers[0].label), "acme");
    g.fed_peers[0].is_up = true;
    snprintf(g.fed_peers[1].label, sizeof(g.fed_peers[1].label), "globex");
    g.fed_peers[1].is_up = false;

    char metrics_buf[16384];
    size_t metrics_len = 0;
    CHECK(hub_metrics_render(&m, &g, metrics_buf, sizeof(metrics_buf), &metrics_len) == ERR_OK);
    CHECK(metrics_len > 0 && metrics_buf[metrics_len] == '\0');
    CHECK(strstr(metrics_buf, "clack_process_uptime_seconds 90061\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_process_resident_memory_bytes 33554432\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_tls_cert_expiry_timestamp_seconds 1800000000\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_huddles_active 2\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_udp_relay_packets_total 9001\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_udp_relay_drops_total 7\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_sqlite_wal_bytes 65536\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_last_backup_timestamp_seconds 1797800000\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_federation_peer_up{peer=\"acme\"} 1\n") != NULL);
    CHECK(strstr(metrics_buf, "clack_federation_peer_up{peer=\"globex\"} 0\n") != NULL);

    char tiny[32];
    size_t tiny_len = 0;
    CHECK(hub_metrics_render(&m, &g, tiny, sizeof(tiny), &tiny_len) == ERR_BUFFER_TOO_SMALL);
    CHECK(tiny[0] == '\0');

    char health_buf[512];
    size_t health_len = 0;
    CHECK(hub_health_render(&g, health_buf, sizeof(health_buf), &health_len) == ERR_OK);
    CHECK(strstr(health_buf, "\"status\":\"ok\"") != NULL);
    CHECK(strstr(health_buf, "\"uptime_seconds\":90061") != NULL);

    HubStatusSummary summary = {0};
    hub_status_parse_healthz(str_make(health_buf, health_len), &summary);
    hub_status_parse_metrics(str_make(metrics_buf, metrics_len), &summary);
    CHECK(summary.is_healthy && summary.has_healthz);
    CHECK(summary.uptime_seconds == 90061u);
    CHECK(summary.rss_bytes == 33554432u);
    CHECK(summary.users_online == 9u && summary.users_total == 30u);
    CHECK(summary.connections_active == 14u && summary.huddles_active == 2u);
    CHECK(summary.messages_total == 1200u && summary.messages_stored_total == 150u);
    CHECK(summary.segment_bytes == 5242880u && summary.blob_bytes == 10485760u && summary.blob_files == 18u);
    CHECK(summary.sqlite_wal_bytes == 65536u && summary.last_backup_unix == 1797800000u);
    CHECK(summary.tls_enabled == 1u && summary.tls_cert_expiry_unix == 1800000000u);
    CHECK(summary.auth_refusals_total == 5u && summary.tls_handshake_failures_total == 3u);
    CHECK(summary.udp_relay_packets_total == 9001u && summary.udp_relay_drops_total == 7u);
    CHECK(summary.fed_peer_count == 2u);
    CHECK(strcmp(summary.fed_peers[0].label, "acme") == 0 && summary.fed_peers[0].is_up);
    CHECK(strcmp(summary.fed_peers[1].label, "globex") == 0 && !summary.fed_peers[1].is_up);

    bool has_p50 = false;
    bool has_p95 = false;
    double p50 = hub_status_quantile_ms(&summary, 0.50, &has_p50);
    double p95 = hub_status_quantile_ms(&summary, 0.95, &has_p95);
    CHECK(has_p50 && p50 > 0.25 && p50 <= 0.50);
    CHECK(has_p95 && p95 > 2.50 && p95 <= 5.00);

    char formatted[2048];
    size_t fmt_len = 0;
    CHECK(hub_status_format(&summary, 1798000000, formatted, sizeof(formatted), &fmt_len) == ERR_OK);
    CHECK(strstr(formatted, "Health:      ok") != NULL);
    CHECK(strstr(formatted, "1d 1h 1m 1s") != NULL);
    CHECK(strstr(formatted, "acme=up, globex=down") != NULL);
    CHECK(strstr(formatted, "cert expires in 23d") != NULL);
    CHECK(strstr(formatted, "9001 packets forwarded") != NULL);

    CHECK(hub_status_format(&summary, 1800000100, formatted, sizeof(formatted), &fmt_len) == ERR_OK);
    CHECK(strstr(formatted, "CERTIFICATE EXPIRED") != NULL);
}

static void test_label_escaping_and_empty_histogram(void) {
    HubMetrics m = {0};
    HubGauges g = {0};
    g.fed_peer_count = 1u;
    snprintf(g.fed_peers[0].label, sizeof(g.fed_peers[0].label), "a\"b\\c");
    g.fed_peers[0].is_up = true;
    char out[8192];
    size_t len = 0;
    CHECK(hub_metrics_render(&m, &g, out, sizeof(out), &len) == ERR_OK);
    CHECK(strstr(out, "clack_federation_peer_up{peer=\"a\\\"b\\\\c\"} 1\n") != NULL);

    HubStatusSummary empty = {0};
    bool has = true;
    CHECK(hub_status_quantile_ms(&empty, 0.95, &has) == 0.0 && !has);
    char formatted[2048];
    size_t flen = 0;
    CHECK(hub_status_format(&empty, 1798000000, formatted, sizeof(formatted), &flen) == ERR_OK);
    CHECK(strstr(formatted, "Last backup: never") != NULL);
    CHECK(strstr(formatted, "p95 n/a") != NULL);
}

static void test_json_logging(void) {
    CHECK(log_get_format() == LOG_FORMAT_TEXT);
    log_set_format(LOG_FORMAT_JSON);
    CHECK(log_get_format() == LOG_FORMAT_JSON);
    log_set_format(LOG_FORMAT_TEXT);

    char out[1024];
    size_t len = log_format_json(0, LOG_LEVEL_INFO, "/src/server/hub.c", 42, "hello \"world\"\\path\n\t\x01", out,
                                 sizeof(out));
    CHECK(len > 0 && out[len - 1u] == '\n');
    JsonToken toks[32];
    size_t count = 0;
    CHECK(json_parse(out, len, toks, 32u, &count) == ERR_OK);
    CHECK(count > 0 && toks[0].type == JSON_OBJECT);

    int32_t ts = json_object_find(out, toks, count, 0, "ts");
    int32_t lvl = json_object_find(out, toks, count, 0, "level");
    int32_t file = json_object_find(out, toks, count, 0, "file");
    int32_t line = json_object_find(out, toks, count, 0, "line");
    int32_t msg = json_object_find(out, toks, count, 0, "msg");
    CHECK(ts > 0 && json_string_equals(out, &toks[ts], "1970-01-01T00:00:00.000Z"));
    CHECK(lvl > 0 && json_string_equals(out, &toks[lvl], "info"));
    CHECK(file > 0 && json_string_equals(out, &toks[file], "hub.c"));
    int64_t line_val = 0;
    CHECK(line > 0 && json_int64(out, &toks[line], &line_val) == ERR_OK && line_val == 42);
    char decoded[256];
    size_t dlen = 0;
    CHECK(msg > 0 && json_string_decode(out, &toks[msg], decoded, sizeof(decoded), &dlen) == ERR_OK);
    CHECK(strcmp(decoded, "hello \"world\"\\path\n\t\x01") == 0);

    size_t len2 = log_format_json(951827696789ll, LOG_LEVEL_ERROR, "C:\\clack\\server\\ops.c", 99, "boom", out,
                                  sizeof(out));
    CHECK(len2 > 0);
    CHECK(strstr(out, "\"ts\":\"2000-02-29T12:34:56.789Z\"") != NULL);
    CHECK(strstr(out, "\"level\":\"error\"") != NULL);
    CHECK(strstr(out, "\"file\":\"ops.c\"") != NULL);
}

static void test_utc_tm_conversion(void) {
    struct tm epoch = {.tm_year = 70, .tm_mon = 0, .tm_mday = 1, .tm_hour = 0, .tm_min = 0, .tm_sec = 0};
    int64_t secs = -1;
    CHECK(plat_tm_to_utc_seconds(&epoch, &secs) && secs == 0);

    struct tm leap = {.tm_year = 100, .tm_mon = 1, .tm_mday = 29, .tm_hour = 0, .tm_min = 0, .tm_sec = 0};
    CHECK(plat_tm_to_utc_seconds(&leap, &secs) && secs == 951782400);

    struct tm bad = {.tm_year = 126, .tm_mon = 12, .tm_mday = 1};
    CHECK(!plat_tm_to_utc_seconds(&bad, &secs));
}

int main(void) {
    RUN_TEST(test_metrics_and_status_roundtrip);
    RUN_TEST(test_label_escaping_and_empty_histogram);
    RUN_TEST(test_json_logging);
    RUN_TEST(test_utc_tm_conversion);
    return test_finish("hub_metrics");
}
