#include "ops/hub_status.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/compat.h"
#include "core/json.h"
#include "net/link.h"
#include "platform/plat_net.h"

#define HUB_STATUS_DEFAULT_PORT 9200u
#define HUB_STATUS_TIMEOUT_MS   3000
#define HUB_STATUS_HTTP_MAX     32768u
#define HUB_STATUS_JSON_TOKENS  64u

static void status_copy_json_str(const char *src, const JsonToken *toks, size_t count, int32_t obj, const char *key,
                                 char *out, size_t cap) {
    int32_t idx = json_object_find(src, toks, count, obj, key);
    if (idx < 0 || toks[idx].type != JSON_STRING) {
        return;
    }
    size_t out_len = 0;
    if (json_string_decode(src, &toks[idx], out, cap, &out_len) != ERR_OK) {
        out[0] = '\0';
    }
}

void hub_status_parse_healthz(StrSlice json, HubStatusSummary *summary) {
    if (summary == NULL || json.ptr == NULL || json.len == 0) {
        return;
    }
    JsonToken toks[HUB_STATUS_JSON_TOKENS];
    size_t count = 0;
    if (json_parse(json.ptr, json.len, toks, HUB_STATUS_JSON_TOKENS, &count) != ERR_OK || count == 0 ||
        toks[0].type != JSON_OBJECT) {
        return;
    }
    summary->has_healthz = true;
    status_copy_json_str(json.ptr, toks, count, 0, "status", summary->status_text, sizeof(summary->status_text));
    status_copy_json_str(json.ptr, toks, count, 0, "db", summary->db_status, sizeof(summary->db_status));
    status_copy_json_str(json.ptr, toks, count, 0, "segment_log", summary->seglog_status,
                         sizeof(summary->seglog_status));
    status_copy_json_str(json.ptr, toks, count, 0, "version", summary->version, sizeof(summary->version));
    int32_t up_idx = json_object_find(json.ptr, toks, count, 0, "uptime_seconds");
    int64_t up_val = 0;
    if (up_idx >= 0 && json_int64(json.ptr, &toks[up_idx], &up_val) == ERR_OK && up_val >= 0) {
        summary->uptime_seconds = (uint64_t)up_val;
    }
    summary->is_healthy = strcmp(summary->status_text, "ok") == 0;
}

static bool status_parse_u64(StrSlice s, uint64_t *out) {
    if (s.len == 0 || s.len >= 32u) {
        return false;
    }
    char buf[32];
    memcpy(buf, s.ptr, s.len);
    buf[s.len] = '\0';
    if (buf[0] == '-' || buf[0] == '+') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long val = strtoull(buf, &end, 10);
    if (errno != 0 || end == buf || *end != '\0') {
        return false;
    }
    *out = (uint64_t)val;
    return true;
}

static bool status_parse_double(StrSlice s, double *out) {
    if (s.len == 0 || s.len >= 64u) {
        return false;
    }
    char buf[64];
    memcpy(buf, s.ptr, s.len);
    buf[s.len] = '\0';
    errno = 0;
    char *end = NULL;
    double val = strtod(buf, &end);
    if (errno != 0 || end == buf || *end != '\0') {
        return false;
    }
    *out = val;
    return true;
}

static bool status_extract_label(StrSlice metric, const char *prefix, StrSlice *out_val) {
    size_t plen = strlen(prefix);
    if (metric.len <= plen + 2u || memcmp(metric.ptr, prefix, plen) != 0) {
        return false;
    }
    const char *start = metric.ptr + plen;
    const char *end = metric.ptr + metric.len;
    const char *quote = memchr(start, '"', (size_t)(end - start));
    if (quote == NULL) {
        return false;
    }
    *out_val = str_make(start, (size_t)(quote - start));
    return true;
}

static void status_apply_scalar(StrSlice name, uint64_t val, HubStatusSummary *s) {
    typedef struct {
        const char *key;
        uint64_t *field;
    } ScalarMap;
    const ScalarMap map[] = {
        {"clack_up", &s->up},
        {"clack_process_uptime_seconds", &s->uptime_seconds},
        {"clack_process_resident_memory_bytes", &s->rss_bytes},
        {"clack_connections_active", &s->connections_active},
        {"clack_users_online", &s->users_online},
        {"clack_users_total", &s->users_total},
        {"clack_channels_total", &s->channels_total},
        {"clack_huddles_active", &s->huddles_active},
        {"clack_messages_total", &s->messages_total},
        {"clack_messages_stored_total", &s->messages_stored_total},
        {"clack_segment_bytes", &s->segment_bytes},
        {"clack_blob_files", &s->blob_files},
        {"clack_blob_bytes", &s->blob_bytes},
        {"clack_sqlite_wal_bytes", &s->sqlite_wal_bytes},
        {"clack_last_backup_timestamp_seconds", &s->last_backup_unix},
        {"clack_tls_enabled", &s->tls_enabled},
        {"clack_tls_cert_expiry_timestamp_seconds", &s->tls_cert_expiry_unix},
        {"clack_auth_refusals_total", &s->auth_refusals_total},
        {"clack_tls_handshake_failures_total", &s->tls_handshake_failures_total},
        {"clack_udp_relay_packets_total", &s->udp_relay_packets_total},
        {"clack_udp_relay_drops_total", &s->udp_relay_drops_total},
        {"clack_fanout_latency_seconds_count", &s->fanout_count},
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (str_equals(name, str_from_cstr(map[i].key))) {
            *map[i].field = val;
            return;
        }
    }
}

static void status_parse_metric_line(StrSlice line, HubStatusSummary *s) {
    while (line.len > 0 && (line.ptr[line.len - 1u] == '\r' || line.ptr[line.len - 1u] == ' ')) {
        line.len--;
    }
    if (line.len == 0 || line.ptr[0] == '#') {
        return;
    }
    const char *sp = memchr(line.ptr, ' ', line.len);
    if (sp == NULL) {
        return;
    }
    StrSlice key = str_make(line.ptr, (size_t)(sp - line.ptr));
    const char *vstart = sp + 1;
    const char *vend = line.ptr + line.len;
    while (vstart < vend && *vstart == ' ') {
        vstart++;
    }
    StrSlice val_slice = str_make(vstart, (size_t)(vend - vstart));
    uint64_t uval = 0;
    if (!status_parse_u64(val_slice, &uval)) {
        return;
    }
    StrSlice label = {0};
    if (status_extract_label(key, "clack_fanout_latency_seconds_bucket{le=\"", &label)) {
        if (s->fanout_bucket_count < HUB_STATUS_MAX_BUCKETS) {
            HubStatusBucket *b = &s->fanout_buckets[s->fanout_bucket_count];
            b->count = uval;
            if (str_equals(label, str_from_cstr("+Inf"))) {
                b->is_inf = true;
                b->le_seconds = 0.0;
                s->fanout_bucket_count++;
            } else if (status_parse_double(label, &b->le_seconds)) {
                b->is_inf = false;
                s->fanout_bucket_count++;
            }
        }
        return;
    }
    if (status_extract_label(key, "clack_federation_peer_up{peer=\"", &label)) {
        if (s->fed_peer_count < HUB_STATUS_MAX_FED_PEERS && label.len > 0) {
            HubStatusFedPeer *p = &s->fed_peers[s->fed_peer_count++];
            size_t take = (label.len < sizeof(p->label) - 1u) ? label.len : sizeof(p->label) - 1u;
            memcpy(p->label, label.ptr, take);
            p->label[take] = '\0';
            p->is_up = (uval != 0);
        }
        return;
    }
    status_apply_scalar(key, uval, s);
}

void hub_status_parse_metrics(StrSlice text, HubStatusSummary *summary) {
    if (summary == NULL || text.ptr == NULL || text.len == 0) {
        return;
    }
    size_t pos = 0;
    while (pos < text.len) {
        const char *nl = memchr(text.ptr + pos, '\n', text.len - pos);
        size_t len = (nl != NULL) ? (size_t)(nl - (text.ptr + pos)) : (text.len - pos);
        status_parse_metric_line(str_make(text.ptr + pos, len), summary);
        pos += len + ((nl != NULL) ? 1u : 0u);
    }
    if (!summary->has_healthz) {
        summary->is_healthy = (summary->up == 1u);
    }
}

double hub_status_quantile_ms(const HubStatusSummary *summary, double q, bool *out_has_value) {
    if (out_has_value != NULL) {
        *out_has_value = false;
    }
    if (summary == NULL || summary->fanout_count == 0 || summary->fanout_bucket_count == 0 || q < 0.0 || q > 1.0) {
        return 0.0;
    }
    double rank = q * (double)summary->fanout_count;
    double prev_le = 0.0;
    uint64_t prev_count = 0;
    for (uint32_t i = 0; i < summary->fanout_bucket_count; i++) {
        const HubStatusBucket *b = &summary->fanout_buckets[i];
        if (b->is_inf) {
            if (out_has_value != NULL) {
                *out_has_value = true;
            }
            return prev_le * 1000.0;
        }
        if ((double)b->count >= rank) {
            if (out_has_value != NULL) {
                *out_has_value = true;
            }
            if (b->count <= prev_count) {
                return b->le_seconds * 1000.0;
            }
            double frac = (rank - (double)prev_count) / (double)(b->count - prev_count);
            return (prev_le + (b->le_seconds - prev_le) * frac) * 1000.0;
        }
        prev_le = b->le_seconds;
        prev_count = b->count;
    }
    return 0.0;
}

typedef struct {
    char *out;
    size_t cap;
    size_t len;
    bool overflow;
} StatusWriter;

CLACK_PRINTF(2, 3)
static void sw_printf(StatusWriter *w, const char *fmt, ...) {
    if (w->overflow) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(w->out + w->len, w->cap - w->len, fmt, args);
    va_end(args);
    if (n < 0 || (size_t)n >= w->cap - w->len) {
        w->overflow = true;
        return;
    }
    w->len += (size_t)n;
}

static void status_fmt_bytes(uint64_t bytes, char out[32]) {
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        snprintf(out, 32u, "%.2f GiB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ull * 1024ull) {
        snprintf(out, 32u, "%.1f MiB", (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ull) {
        snprintf(out, 32u, "%.1f KiB", (double)bytes / 1024.0);
    } else {
        snprintf(out, 32u, "%" PRIu64 " B", bytes);
    }
}

static void status_fmt_duration(uint64_t secs, char out[32]) {
    uint64_t days = secs / 86400u;
    uint64_t hours = (secs % 86400u) / 3600u;
    uint64_t mins = (secs % 3600u) / 60u;
    uint64_t rem = secs % 60u;
    if (days > 0) {
        snprintf(out, 32u, "%" PRIu64 "d %" PRIu64 "h %" PRIu64 "m %" PRIu64 "s", days, hours, mins, rem);
    } else if (hours > 0) {
        snprintf(out, 32u, "%" PRIu64 "h %" PRIu64 "m %" PRIu64 "s", hours, mins, rem);
    } else if (mins > 0) {
        snprintf(out, 32u, "%" PRIu64 "m %" PRIu64 "s", mins, rem);
    } else {
        snprintf(out, 32u, "%" PRIu64 "s", rem);
    }
}

static void status_fmt_quantile(const HubStatusSummary *s, double q, char out[24]) {
    bool has = false;
    double ms = hub_status_quantile_ms(s, q, &has);
    if (!has) {
        snprintf(out, 24u, "n/a");
    } else {
        snprintf(out, 24u, "%.2f ms", ms);
    }
}

static void status_format_tls_and_fed(StatusWriter *w, const HubStatusSummary *s, int64_t now_unix) {
    if (s->tls_enabled != 0) {
        if (s->tls_cert_expiry_unix > 0 && now_unix > 0) {
            int64_t rem = (int64_t)s->tls_cert_expiry_unix - now_unix;
            if (rem <= 0) {
                sw_printf(w, "  TLS 1.3:     enabled (CERTIFICATE EXPIRED)\n");
            } else {
                sw_printf(w, "  TLS 1.3:     enabled (cert expires in %" PRId64 "d)\n", rem / 86400);
            }
        } else {
            sw_printf(w, "  TLS 1.3:     enabled\n");
        }
    } else {
        sw_printf(w, "  TLS 1.3:     disabled\n");
    }
    if (s->fed_peer_count > 0) {
        sw_printf(w, "  Federation:  ");
        for (uint32_t i = 0; i < s->fed_peer_count; i++) {
            sw_printf(w, "%s%s=%s", (i > 0) ? ", " : "", s->fed_peers[i].label,
                      s->fed_peers[i].is_up ? "up" : "down");
        }
        sw_printf(w, "\n");
    }
}

static void status_format_overview(StatusWriter *w, const HubStatusSummary *s) {
    const char *status = (s->status_text[0] != '\0') ? s->status_text : (s->is_healthy ? "ok" : "unhealthy");
    const char *db_st = (s->db_status[0] != '\0') ? s->db_status : (s->is_healthy ? "ok" : "unknown");
    const char *seg_st = (s->seglog_status[0] != '\0') ? s->seglog_status : (s->is_healthy ? "ok" : "unknown");
    char uptime_str[32], rss_str[32], seg_str[32], blob_str[32], wal_str[32];
    status_fmt_duration(s->uptime_seconds, uptime_str);
    status_fmt_bytes(s->rss_bytes, rss_str);
    status_fmt_bytes(s->segment_bytes, seg_str);
    status_fmt_bytes(s->blob_bytes, blob_str);
    status_fmt_bytes(s->sqlite_wal_bytes, wal_str);
    if (s->version[0] != '\0') {
        sw_printf(w, "Clack Server Status (v%s)\n", s->version);
    } else {
        sw_printf(w, "Clack Server Status\n");
    }
    sw_printf(w, "  Health:      %s (db: %s, segment_log: %s)\n", status, db_st, seg_st);
    sw_printf(w, "  Uptime:      %s  |  RSS: %s\n", uptime_str, rss_str);
    sw_printf(w, "  Users:       %" PRIu64 " online / %" PRIu64 " total  |  Connections: %" PRIu64
                 "  |  Huddles: %" PRIu64 "\n",
              s->users_online, s->users_total, s->connections_active, s->huddles_active);
    sw_printf(w, "  Messages:    %" PRIu64 " total (%" PRIu64 " since start)  |  Channels: %" PRIu64 "\n",
              s->messages_total, s->messages_stored_total, s->channels_total);
    sw_printf(w, "  Storage:     segments %s  |  blobs %s (%" PRIu64 " files)  |  WAL %s\n", seg_str, blob_str,
              s->blob_files, wal_str);
}

static void status_format_backup(StatusWriter *w, const HubStatusSummary *s, int64_t now_unix) {
    if (s->last_backup_unix == 0) {
        sw_printf(w, "  Last backup: never\n");
        return;
    }
    uint64_t age = (now_unix > 0 && (uint64_t)now_unix > s->last_backup_unix)
                       ? ((uint64_t)now_unix - s->last_backup_unix)
                       : 0u;
    char age_str[32];
    status_fmt_duration(age, age_str);
    sw_printf(w, "  Last backup: %s ago (unix %" PRIu64 ")\n", age_str, s->last_backup_unix);
}

static void status_format_activity(StatusWriter *w, const HubStatusSummary *s) {
    char p50[24], p95[24], p99[24];
    status_fmt_quantile(s, 0.50, p50);
    status_fmt_quantile(s, 0.95, p95);
    status_fmt_quantile(s, 0.99, p99);
    sw_printf(w, "  Fan-out:     p50 %s  |  p95 %s  |  p99 %s  (%" PRIu64 " samples)\n", p50, p95, p99,
              s->fanout_count);
    sw_printf(w, "  Security:    auth refusals %" PRIu64 "  |  TLS handshake failures %" PRIu64 "\n",
              s->auth_refusals_total, s->tls_handshake_failures_total);
    sw_printf(w, "  UDP relay:   %" PRIu64 " packets forwarded  |  %" PRIu64 " dropped\n",
              s->udp_relay_packets_total, s->udp_relay_drops_total);
}

ErrCode hub_status_format(const HubStatusSummary *s, int64_t now_unix, char *out, size_t cap, size_t *out_len) {
    if (s == NULL || out == NULL || out_len == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    StatusWriter w = {.out = out, .cap = cap, .len = 0, .overflow = false};
    out[0] = '\0';
    status_format_overview(&w, s);
    status_format_backup(&w, s, now_unix);
    status_format_tls_and_fed(&w, s, now_unix);
    status_format_activity(&w, s);
    if (w.overflow) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.len;
    return ERR_OK;
}

static int status_remaining_ms(int64_t deadline_ms) {
    int64_t rem = deadline_ms - link_now_ms();
    if (rem <= 0) {
        return 0;
    }
    return (rem > HUB_STATUS_TIMEOUT_MS) ? HUB_STATUS_TIMEOUT_MS : (int)rem;
}

static ErrCode status_connect_one(const struct addrinfo *ai, int64_t deadline_ms, int *out_fd) {
    int fd = plat_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) {
        return ERR_IO;
    }
    if (!plat_socket_set_nonblocking(fd)) {
        plat_socket_close(fd);
        return ERR_IO;
    }
    int rc = plat_connect(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen);
    if (rc < 0 && errno != EINPROGRESS && errno != EWOULDBLOCK) {
        plat_socket_close(fd);
        return ERR_IO;
    }
    if (rc < 0) {
        int wait_ms = status_remaining_ms(deadline_ms);
        PlatPollFd pfd = plat_pollfd(fd, POLLOUT);
        int so_err = 0;
        if (wait_ms <= 0 || plat_poll(&pfd, 1u, wait_ms) <= 0 ||
            !plat_getsockopt_int(fd, SOL_SOCKET, SO_ERROR, &so_err) || so_err != 0) {
            plat_socket_close(fd);
            return ERR_IO;
        }
    }
    *out_fd = fd;
    return ERR_OK;
}

static ErrCode status_connect(const char *host, uint16_t port, int64_t deadline_ms, int *out_fd) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || res == NULL) {
        return ERR_IO;
    }
    ErrCode err = ERR_IO;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        if (status_connect_one(ai, deadline_ms, out_fd) == ERR_OK) {
            err = ERR_OK;
            break;
        }
    }
    freeaddrinfo(res);
    return err;
}

static ErrCode status_send_all(int fd, const char *buf, size_t len, int64_t deadline_ms) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = plat_send(fd, buf + sent, len - sent);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
            return ERR_IO;
        }
        int wait_ms = status_remaining_ms(deadline_ms);
        PlatPollFd pfd = plat_pollfd(fd, POLLOUT);
        if (wait_ms <= 0 || plat_poll(&pfd, 1u, wait_ms) <= 0) {
            return ERR_IO;
        }
    }
    return ERR_OK;
}

static ErrCode status_recv_all(int fd, char *buf, size_t cap, int64_t deadline_ms, size_t *out_len) {
    size_t used = 0;
    while (used + 1u < cap) {
        ssize_t n = plat_recv(fd, buf + used, cap - 1u - used);
        if (n > 0) {
            used += (size_t)n;
            continue;
        }
        if (n == 0) {
            break;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            return ERR_IO;
        }
        int wait_ms = status_remaining_ms(deadline_ms);
        PlatPollFd pfd = plat_pollfd(fd, POLLIN);
        if (wait_ms <= 0 || plat_poll(&pfd, 1u, wait_ms) <= 0) {
            return ERR_IO;
        }
    }
    buf[used] = '\0';
    *out_len = used;
    return (used > 0) ? ERR_OK : ERR_IO;
}

static ErrCode status_split_http(const char *raw, size_t raw_len, int *out_code, StrSlice *out_body) {
    if (raw_len < 12u || memcmp(raw, "HTTP/1.", 7u) != 0 || raw[8] != ' ') {
        return ERR_IO;
    }
    char code_buf[4] = {raw[9], raw[10], raw[11], '\0'};
    char *end = NULL;
    errno = 0;
    unsigned long code = strtoul(code_buf, &end, 10);
    if (errno != 0 || end != code_buf + 3 || code > 999u) {
        return ERR_IO;
    }
    size_t body_off = 0;
    for (size_t i = 0; i + 3u < raw_len; i++) {
        if (memcmp(raw + i, "\r\n\r\n", 4u) == 0) {
            body_off = i + 4u;
            break;
        }
    }
    if (body_off == 0) {
        for (size_t i = 0; i + 1u < raw_len; i++) {
            if (raw[i] == '\n' && raw[i + 1u] == '\n') {
                body_off = i + 2u;
                break;
            }
        }
    }
    if (body_off == 0) {
        return ERR_IO;
    }
    *out_code = (int)code;
    *out_body = str_make(raw + body_off, raw_len - body_off);
    return ERR_OK;
}

static ErrCode status_http_get(const char *host, uint16_t port, const char *path, char *raw, size_t raw_cap,
                               int *out_code, StrSlice *out_body) {
    int64_t deadline = link_now_ms() + HUB_STATUS_TIMEOUT_MS;
    int fd = -1;
    ErrCode err = status_connect(host, port, deadline, &fd);
    if (err != ERR_OK) {
        return err;
    }
    char req[256];
    int n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s:%u\r\nConnection: close\r\n\r\n", path, host,
                     (unsigned)port);
    size_t raw_len = 0;
    if (n <= 0 || (size_t)n >= sizeof(req)) {
        err = ERR_BUFFER_TOO_SMALL;
    } else {
        err = status_send_all(fd, req, (size_t)n, deadline);
    }
    if (err == ERR_OK) {
        err = status_recv_all(fd, raw, raw_cap, deadline, &raw_len);
    }
    plat_socket_close(fd);
    if (err == ERR_OK) {
        err = status_split_http(raw, raw_len, out_code, out_body);
    }
    return err;
}

ErrCode hub_status_fetch(const char *host, uint16_t port, HubStatusSummary *out_summary, int *out_http_status) {
    if (out_summary == NULL) {
        return ERR_INVALID_ARG;
    }
    HubStatusSummary summary = {0};
    const char *target = host;
    if (target == NULL || target[0] == '\0' || strcmp(target, "0.0.0.0") == 0 || strcmp(target, "::") == 0) {
        target = "127.0.0.1";
    }
    uint16_t target_port = (port != 0) ? port : HUB_STATUS_DEFAULT_PORT;
    char *raw = malloc(HUB_STATUS_HTTP_MAX);
    if (raw == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    int health_code = 0;
    int metrics_code = 0;
    StrSlice body = {0};
    ErrCode h_err = status_http_get(target, target_port, "/healthz", raw, HUB_STATUS_HTTP_MAX, &health_code, &body);
    if (h_err == ERR_OK) {
        hub_status_parse_healthz(body, &summary);
    }
    ErrCode m_err = status_http_get(target, target_port, "/metrics", raw, HUB_STATUS_HTTP_MAX, &metrics_code, &body);
    if (m_err == ERR_OK && metrics_code == 200) {
        hub_status_parse_metrics(body, &summary);
    }
    free(raw);
    raw = NULL;
    if (h_err != ERR_OK && m_err != ERR_OK) {
        return ERR_IO;
    }
    if (out_http_status != NULL) {
        *out_http_status = (h_err == ERR_OK) ? health_code : metrics_code;
    }
    *out_summary = summary;
    return ERR_OK;
}
