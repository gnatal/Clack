# `server/ops/` Notes

Loopback admin listener, metrics, live reload and the --status monitor.

## `hub_admin.c`
- **File overview:** Admin HTTP listener (Part 13): GET /healthz and GET /metrics for container health checks and Prometheus. It is deliberately tiny and hostile-input safe: at most HUB_ADMIN_MAX_CONNS connections, each with fixed buffers (no allocation per request); the request (line + headers) must fit HUB_ADMIN_REQUEST_BYTES and the whole exchange must finish within HUB_ADMIN_TIMEOUT_MS (no slowloris); only two exact paths answer (plus, with a token configured, the authenticated SCIM 2.0 API in hub_scim.c); nothing echoes request bytes; it binds 127.0.0.1 unless the operator chooses otherwise, and serves counts only (no names, no message data, no keys).
- `plat_socket_close(fd);` — Full: the scraper retries; we never queue unbounded work.
- `void hub_admin_respond(HubAdminConn *c, int status, const char *reason, const char *content_t...` — Status line + headers + body into the connection's fixed response buffer.
- `static void hub_admin_route(Hub *hub, HubAdminConn *c) {` — "GET <path> HTTP/1.x" exactly; anything else is refused without echoing it.
- `hub_scim_route(hub, c);` — Part 21: authenticated provisioning.
- `hub_admin_conn_close(c);` — Connection: close.
- `hub_admin_conn_close(&hub->ops.admin_conns[i]);` — Too slow: dropped.

## `hub_metrics.c`
- `typedef struct {` — Appends formatted text; once anything fails to fit, the writer stays failed.
- `static void tw_label_escaped(TextWriter *w, const char *text) {` — Escapes quotes, backslashes, and newlines in Prometheus label values and drops other control characters.
- `static void hub_metrics_render_fed_peers(TextWriter *w, const HubGauges *g) {` — Emits clack_federation_peer_up{peer="..."} series only when at least one federation peer is configured.

## `hub_metrics.h`
- `#define HUB_FANOUT_BUCKETS 12u` — Operational counters for the admin listener's GET /metrics (Part 13), in Prometheus text exposition format. Pure: no I/O, no allocation. Counts and sizes only: never user names, message bodies or keys.
- `uint64_t fanout_bucket_counts[HUB_FANOUT_BUCKETS];` — Fan-out latency: time to encrypt and queue one stored message for every synced member connection. Per-bucket (non-cumulative) counts.
- `uint64_t fanout_overflow_count;` — Above the largest bucket bound.
- `uint64_t messages_stored_total;` — Since this process started.
- `typedef struct {` — Point-in-time values the hub fills in when a scrape arrives.
- `extern const uint64_t HUB_FANOUT_BUCKET_US[HUB_FANOUT_BUCKETS];` — Upper bounds of the histogram buckets, in microseconds.
- `ErrCode hub_metrics_render(const HubMetrics *metrics, const HubGauges *gauges, char *out, siz...` — Renders the whole exposition into out (always NUL-terminated on success).
- `ErrCode hub_health_render(const HubGauges *gauges, char *out, size_t cap, size_t *out_len);` — The /healthz JSON body. ERR_OK even when unhealthy (the status is in it).

## `hub_ops.c`
- **File overview:** Self-hosting operations (Part 13): workspace identity, native TLS 1.3, live reload (SIGHUP), certificate renewal pick-up and health gauges.
- `static bool hub_live_has_tls(const HubLiveSettings *live) {` — TLS
- `static ErrCode hub_load_tls(const HubLiveSettings *live, TlsContext **out_ctx) {` — A fresh server context from the configured files. Both paths or neither: half a TLS configuration is a mistake, never a reason to go plaintext.
- `static ErrCode hub_install_tls(Hub *hub, const HubLiveSettings *live) {` — Swaps in a new context. Open connections keep the old one (OpenSSL reference-counts it), so a renewal never drops anyone.
- `LOG_WARN("tls: enabling or disabling TLS needs a restart; keeping the current mode");` — Turning TLS on or off under live clients would strand them.
- `static const char *hub_registration_name(ProtoRegistration mode) {` — Live reload
- `ErrCode tls_err = hub_install_tls(hub, settings);` — Re-reads renewed files too.
- `memcpy(next.tls_cert_path, hub->config.live.tls_cert_path, sizeof(next.tls_cert_path));` — Keep serving with the certificate that works.
- `LOG_INFO("settings applied: registration=%s, %u posts/s (burst %u), %u handle suffix(es)",` — Existing buckets keep their tokens; the new limits apply from the next refill.
- `atomic_store(&hub->ops.should_reload, true);` — Only an atomic store and write(2) / send(): async-signal-safe.
- `void hub_maintenance(Hub *hub, int64_t now_ms) {` — Certificate renewal (e.g. Caddy or certbot rewrote the files): reload when either file's modification time changed. Checked once a minute.
- `hub_retention_tick(hub, hub_wall_clock_ms());` — Part 21: retention + blob GC.
- `uint16_t hub_admin_port(const Hub *hub) {` — Accessors and gauges
- `g.is_segment_log_healthy = hub->seglog != NULL && hub->seg_dir[0] != '\0' &&` — The log is healthy when its directory is still there and writable.
- `static uint64_t hub_wal_bytes(const char *db_path) {` — Measures `<db_path>-wal` bytes (0 for in-memory or absent WAL) for `clack_sqlite_wal_bytes` and Admin Console health.
- `static uint64_t hub_last_backup_unix(ServerDb *db) {` — Reads `hub_meta.last_backup_at_s` written by `backup.c` after verified `--backup` runs so the live hub reports `clack_last_backup_timestamp_seconds` across processes and restarts.

## `hub_status.c`
- **File overview:** Native CLI status monitor (`clack_server --status`). Pure parsers (`hub_status_parse_healthz` via core/json.h, `hub_status_parse_metrics` for Prometheus text exposition), Prometheus-compatible linear-interpolation histogram quantiles (`hub_status_quantile_ms`), formatter (`hub_status_format`), and timeout-bounded loopback HTTP client (`hub_status_fetch` over plat_net). Never exposes secrets; defaults wildcard bind hosts (`0.0.0.0`, `::`) to `127.0.0.1`.

## `ops_api.h`
- `ErrCode hub_ops_init(Hub *hub);` — --- Live settings, TLS, maintenance (hub_ops.c, Part 13) --- Validates the workspace name and loads TLS (no silent plaintext fallback).
- `void hub_reload(Hub *hub);` — SIGHUP: asks the config's reload_fn for new live settings and applies them.
- `void hub_maintenance(Hub *hub, int64_t now_ms);` — Once a minute: picks up renewed TLS certificate files.
- `ErrCode hub_admin_open(Hub *hub);` — --- Admin HTTP listener (hub_admin.c, Part 13) ---
- `size_t hub_admin_poll_fds(const Hub *hub, PlatPollFd *fds);` — Appends the admin listener and live admin connections to fds; returns the count.
- `void hub_admin_on_poll(Hub *hub, const PlatPollFd *fds, size_t count, int64_t now_ms);` — Handles readiness for the fds hub_admin_poll_fds filled in.
- `void hub_collect_gauges(Hub *hub, HubGauges *out);` — Live gauges for /metrics and /healthz.

## `ops_state.h`
- `#define HUB_ADMIN_REQUEST_BYTES    8192u` — Part 21: room for SCIM bodies.
- `int fd;` — -1 = free slot.
- `int64_t tls_cert_mtime_s;` — Renewal detection (maintenance tick).
- `atomic_bool should_reload;` — Set by hub_request_reload (SIGHUP).
- `int admin_fd;` — -1 when there is no admin listener.
- `HubAdminConn *admin_conns;` — HUB_ADMIN_MAX_CONNS slots.

## `hub_http.c`
- **File overview:** The small HTTP/1.1 listener shared by the admin/SCIM port, incoming webhooks and SAML sign-in: fixed connection slots, one request per connection, bounded buffers and deadlines, driven by the hub's poll loop. Each listener brings its own `HubHttpSpec`, so the webhook port can never reach an admin route.
