#!/usr/bin/env bash
# Lightweight terminal status view for a running clack_server admin listener
# (no Prometheus or jq required; uses curl + awk).
#
# Usage:
#   tools/clack-status.sh [http://127.0.0.1:9200]
#   CLACK_ADMIN_URL=http://127.0.0.1:9200 tools/clack-status.sh
set -euo pipefail

BASE_URL="${1:-${CLACK_ADMIN_URL:-http://127.0.0.1:9200}}"
BASE_URL="${BASE_URL%/}"

if ! command -v curl >/dev/null 2>&1; then
    echo "error: curl is required (or run: clack_server --status)" >&2
    exit 2
fi

HEALTH_BODY="$(curl -fsS --max-time 3 "${BASE_URL}/healthz" 2>/dev/null || true)"
METRICS_BODY="$(curl -fsS --max-time 3 "${BASE_URL}/metrics" 2>/dev/null || true)"

if [[ -z "$HEALTH_BODY" && -z "$METRICS_BODY" ]]; then
    echo "error: could not reach Clack admin listener at ${BASE_URL}" >&2
    exit 1
fi

NOW_UNIX="$(date -u +%s)"

awk -v health="$HEALTH_BODY" -v now_s="$NOW_UNIX" '
function json_str(src, key,    pat, s) {
    pat = "\"" key "\":\"[^\"]*\""
    if (match(src, pat)) {
        s = substr(src, RSTART, RLENGTH)
        sub("^\"[^\"]*\":\"", "", s)
        sub("\"$", "", s)
        return s
    }
    return ""
}
function fmt_bytes(b) {
    if (b >= 1073741824) return sprintf("%.2f GiB", b / 1073741824)
    if (b >= 1048576)    return sprintf("%.1f MiB", b / 1048576)
    if (b >= 1024)       return sprintf("%.1f KiB", b / 1024)
    return sprintf("%d B", b)
}
function fmt_uptime(s,    d, h, m) {
    d = int(s / 86400); s %= 86400
    h = int(s / 3600);  s %= 3600
    m = int(s / 60);    s %= 60
    if (d > 0) return sprintf("%dd %dh %dm %ds", d, h, m, s)
    if (h > 0) return sprintf("%dh %dm %ds", h, m, s)
    if (m > 0) return sprintf("%dm %ds", m, s)
    return sprintf("%ds", s)
}
function quantile_ms(q,    rank, i, prev_le, prev_c, cur_le, cur_c, frac) {
    if (fanout_count <= 0 || nbuckets == 0) return "n/a"
    rank = q * fanout_count
    prev_le = 0; prev_c = 0
    for (i = 1; i <= nbuckets; i++) {
        cur_c = b_cnt[i]
        if (b_inf[i]) return sprintf(">%.2f ms", prev_le * 1000.0)
        cur_le = b_le[i]
        if (cur_c >= rank) {
            if (cur_c <= prev_c) return sprintf("%.2f ms", cur_le * 1000.0)
            frac = (rank - prev_c) / (cur_c - prev_c)
            return sprintf("%.2f ms", (prev_le + (cur_le - prev_le) * frac) * 1000.0)
        }
        prev_le = cur_le
        prev_c = cur_c
    }
    return "n/a"
}
/^#/ || /^[[:space:]]*$/ { next }
/^clack_fanout_latency_seconds_bucket\{le=/ {
    le = $1
    sub(/^.*le="/, "", le); sub(/".*$/, "", le)
    nbuckets++
    if (le == "+Inf") { b_inf[nbuckets] = 1; b_le[nbuckets] = 0 }
    else              { b_inf[nbuckets] = 0; b_le[nbuckets] = le + 0 }
    b_cnt[nbuckets] = $2 + 0
    next
}
/^clack_federation_peer_up\{peer=/ {
    p = $1
    sub(/^.*peer="/, "", p); sub(/".*$/, "", p)
    npeers++
    peer_name[npeers] = p
    peer_up[npeers] = ($2 + 0) ? "up" : "down"
    next
}
{
    m[$1] = $2 + 0
    if ($1 == "clack_fanout_latency_seconds_count") fanout_count = $2 + 0
}
END {
    status = json_str(health, "status")
    if (status == "") status = (m["clack_up"] == 1) ? "ok" : "unhealthy"
    ver = json_str(health, "version")
    db_st = json_str(health, "db")
    seg_st = json_str(health, "segment_log")
    if (db_st == "") db_st = (m["clack_up"] == 1) ? "ok" : "unknown"
    if (seg_st == "") seg_st = (m["clack_up"] == 1) ? "ok" : "unknown"

    printf "Clack Server Status%s\n", (ver != "" ? " (v" ver ")" : "")
    printf "  Health:      %s (db: %s, segment_log: %s)\n", status, db_st, seg_st
    printf "  Uptime:      %s  |  RSS: %s\n", fmt_uptime(m["clack_process_uptime_seconds"]), fmt_bytes(m["clack_process_resident_memory_bytes"])
    printf "  Users:       %d online / %d total  |  Connections: %d  |  Huddles: %d\n", m["clack_users_online"], m["clack_users_total"], m["clack_connections_active"], m["clack_huddles_active"]
    printf "  Messages:    %d total (%d since start)  |  Channels: %d\n", m["clack_messages_total"], m["clack_messages_stored_total"], m["clack_channels_total"]
    printf "  Storage:     segments %s  |  blobs %s (%d files)  |  WAL %s\n", fmt_bytes(m["clack_segment_bytes"]), fmt_bytes(m["clack_blob_bytes"]), m["clack_blob_files"], fmt_bytes(m["clack_sqlite_wal_bytes"])
    if (m["clack_last_backup_timestamp_seconds"] > 0) {
        age = now_s - m["clack_last_backup_timestamp_seconds"]
        if (age < 0) age = 0
        printf "  Last backup: %s ago (unix %d)\n", fmt_uptime(age), m["clack_last_backup_timestamp_seconds"]
    } else {
        printf "  Last backup: never\n"
    }
    if (m["clack_tls_enabled"] == 1) {
        cert_exp = m["clack_tls_cert_expiry_timestamp_seconds"]
        if (cert_exp > 0) {
            rem = cert_exp - now_s
            if (rem <= 0) printf "  TLS 1.3:     enabled (CERTIFICATE EXPIRED)\n"
            else          printf "  TLS 1.3:     enabled (cert expires in %dd)\n", int(rem / 86400)
        } else {
            printf "  TLS 1.3:     enabled\n"
        }
    } else {
        printf "  TLS 1.3:     disabled\n"
    }
    if (npeers > 0) {
        printf "  Federation:  "
        for (i = 1; i <= npeers; i++) {
            printf "%s%s=%s", (i > 1 ? ", " : ""), peer_name[i], peer_up[i]
        }
        printf "\n"
    }
    printf "  Fan-out:     p50 %s  |  p95 %s  |  p99 %s  (%d samples)\n", quantile_ms(0.50), quantile_ms(0.95), quantile_ms(0.99), fanout_count
    printf "  Security:    auth refusals %d  |  TLS handshake failures %d\n", m["clack_auth_refusals_total"], m["clack_tls_handshake_failures_total"]
    printf "  UDP relay:   %d packets forwarded  |  %d dropped\n", m["clack_udp_relay_packets_total"], m["clack_udp_relay_drops_total"]
    exit (status == "ok" ? 0 : 1)
}
' <<< "$METRICS_BODY"
