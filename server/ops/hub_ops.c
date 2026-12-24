#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "hub/hub_ctx.h"
#include "ops/ops_api.h"
#include "enterprise/moderation_api.h"
#include "platform/plat_fs.h"
#include "platform/plat_mem.h"
#include "platform/plat_net.h"
#include "storage/db_blobs.h"

_Static_assert(HUB_METRICS_MAX_FED_PEERS >= HUB_MAX_FED_PEERS, "fed peer gauge capacity");
_Static_assert(HUB_METRICS_PEER_LABEL_MAX > PROTO_MAX_PEER_LABEL_BYTES, "fed peer label capacity");

static const char META_LAST_BACKUP_S[] = "last_backup_at_s";

static bool hub_live_has_tls(const HubLiveSettings *live) {
    return live->tls_cert_path[0] != '\0' || live->tls_key_path[0] != '\0';
}

static int64_t hub_file_mtime_s(const char *path) {
    PlatStat st;
    return (plat_stat(path, &st) == 0) ? (int64_t)st.st_mtime : -1;
}

static ErrCode hub_load_tls(const HubLiveSettings *live, TlsContext **out_ctx) {
    *out_ctx = NULL;
    if (!hub_live_has_tls(live)) {
        return ERR_OK;
    }
    if (live->tls_cert_path[0] == '\0' || live->tls_key_path[0] == '\0') {
        LOG_ERROR("tls: both a certificate and a key file are required");
        return ERR_CONFIG;
    }
    if (!tls_is_supported()) {
        LOG_ERROR("tls: this build has no TLS support (OpenSSL was not found)");
        return ERR_UNAVAILABLE;
    }
    return tls_server_context_create(live->tls_cert_path, live->tls_key_path, out_ctx);
}

static ErrCode hub_install_tls(Hub *hub, const HubLiveSettings *live) {
    TlsContext *fresh = NULL;
    ErrCode err = hub_load_tls(live, &fresh);
    if (err != ERR_OK) {
        return err;
    }
    bool was_tls = hub->tls_ctx != NULL;
    if (was_tls != (fresh != NULL) && hub->listen_fd >= 0) {
        LOG_WARN("tls: enabling or disabling TLS needs a restart; keeping the current mode");
        tls_context_destroy(&fresh);
        return ERR_CONFIG;
    }
    tls_context_destroy(&hub->tls_ctx);
    hub->tls_ctx = fresh;
    if (fresh != NULL) {
        hub->ops.tls_cert_mtime_s = hub_file_mtime_s(live->tls_cert_path);
        hub->ops.tls_key_mtime_s = hub_file_mtime_s(live->tls_key_path);
        LOG_INFO("tls: certificate loaded (TLS 1.3 only)");
    }
    return ERR_OK;
}

ErrCode hub_ops_init(Hub *hub) {
    const char *name = hub->config.workspace_name;
    if (name == NULL || name[0] == '\0') {
        name = HUB_DEFAULT_WORKSPACE_NAME;
    }
    StrSlice slice = str_from_cstr(name);
    if (!proto_workspace_name_is_valid(slice)) {
        LOG_ERROR("invalid workspace name (1-%u bytes of UTF-8, no control characters)",
                  (unsigned)PROTO_MAX_WORKSPACE_NAME_BYTES);
        return ERR_CONFIG;
    }
    memcpy(hub->workspace_name, slice.ptr, slice.len);
    hub->workspace_name[slice.len] = '\0';
    if (hub->config.live.registration > PROTO_REGISTRATION_CLOSED) {
        return ERR_CONFIG;
    }
    hub->ops.next_maintenance_ms = link_now_ms() + HUB_MAINTENANCE_INTERVAL_MS;
    return hub_install_tls(hub, &hub->config.live);
}

static const char *hub_registration_name(ProtoRegistration mode) {
    switch (mode) {
    case PROTO_REGISTRATION_OPEN:        return "open";
    case PROTO_REGISTRATION_INVITE_ONLY: return "invite_only";
    case PROTO_REGISTRATION_CLOSED:      return "closed";
    }
    return "?";
}

ErrCode hub_apply_live_settings(Hub *hub, const HubLiveSettings *settings) {
    if (hub == NULL || settings == NULL || settings->user_rate.burst == 0 || settings->user_rate.per_second == 0 ||
        settings->registration > PROTO_REGISTRATION_CLOSED ||
        settings->handle_suffix_count > HUB_MAX_HANDLE_SUFFIXES ||
        settings->profile_field_count > PROFILE_MAX_CUSTOM_FIELDS) {
        return ERR_INVALID_ARG;
    }
    ErrCode tls_err = hub_install_tls(hub, settings);
    HubLiveSettings next = *settings;
    if (tls_err != ERR_OK) {
        memcpy(next.tls_cert_path, hub->config.live.tls_cert_path, sizeof(next.tls_cert_path));
        memcpy(next.tls_key_path, hub->config.live.tls_key_path, sizeof(next.tls_key_path));
    }
    if (next.register_rate.burst == 0 || next.register_rate.per_second == 0) {
        next.register_rate = (RateLimit){.burst = HUB_REGISTER_BURST, .per_second = HUB_REGISTER_PER_SECOND};
    }
    hub->config.live = next;
    LOG_INFO("settings applied: registration=%s, %u posts/s (burst %u), %u handle suffix(es)",
             hub_registration_name(next.registration), (unsigned)next.user_rate.per_second,
             (unsigned)next.user_rate.burst, (unsigned)next.handle_suffix_count);
    return tls_err;
}

void hub_request_reload(Hub *hub) {
    atomic_store(&hub->ops.should_reload, true);
    plat_wake_signal(hub->wake_write_fd);
}

void hub_reload(Hub *hub) {
    HubLiveSettings settings = hub->config.live;
    if (hub->config.reload_fn != NULL) {
        ErrCode err = hub->config.reload_fn(hub->config.reload_ctx, &settings);
        if (err != ERR_OK) {
            LOG_ERROR("reload: configuration rejected (%s); keeping the current settings", err_str(err));
            return;
        }
    }
    if (hub_apply_live_settings(hub, &settings) == ERR_OK || hub->config.reload_fn != NULL) {
        hub->ops.metrics.config_reloads_total++;
    }
}

void hub_maintenance(Hub *hub, int64_t now_ms) {
    if (now_ms < hub->ops.next_maintenance_ms) {
        return;
    }
    hub->ops.next_maintenance_ms = now_ms + HUB_MAINTENANCE_INTERVAL_MS;
    hub_retention_tick(hub, hub_wall_clock_ms());
    if (hub->tls_ctx == NULL) {
        return;
    }
    int64_t cert_mtime = hub_file_mtime_s(hub->config.live.tls_cert_path);
    int64_t key_mtime = hub_file_mtime_s(hub->config.live.tls_key_path);
    bool has_changed = cert_mtime != hub->ops.tls_cert_mtime_s || key_mtime != hub->ops.tls_key_mtime_s;
    if (has_changed && cert_mtime >= 0 && key_mtime >= 0) {
        LOG_INFO("tls: certificate files changed on disk; reloading");
        HubLiveSettings same = hub->config.live;
        (void)hub_install_tls(hub, &same);
    }
}

uint16_t hub_admin_port(const Hub *hub) {
    return (hub != NULL && hub->ops.admin.fd >= 0) ? hub->ops.admin.port : 0u;
}

bool hub_uses_tls(const Hub *hub) {
    return hub != NULL && hub->tls_ctx != NULL;
}

void hub_identity_fingerprint(const Hub *hub, char out[AUTH_FINGERPRINT_CHARS]) {
    auth_identity_fingerprint(hub->identity.public_key, out);
}

void hub_identity_public(const Hub *hub, uint8_t out[AUTH_IDENTITY_PUBLIC_BYTES]) {
    memcpy(out, hub->identity.public_key, AUTH_IDENTITY_PUBLIC_BYTES);
}

static uint64_t hub_wal_bytes(const char *db_path) {
    if (db_path == NULL || db_path[0] == '\0' || db_path[0] == ':') {
        return 0u;
    }
    char wal[HUB_MAX_PATH_BYTES + 8];
    int n = snprintf(wal, sizeof(wal), "%s-wal", db_path);
    if (n <= 0 || (size_t)n >= sizeof(wal)) {
        return 0u;
    }
    PlatStat st = {0};
    return (plat_stat(wal, &st) == 0 && st.st_size > 0) ? (uint64_t)st.st_size : 0u;
}

static uint64_t hub_last_backup_unix(ServerDb *db) {
    if (db == NULL) {
        return 0u;
    }
    uint8_t raw[8] = {0};
    bool found = false;
    if (sdb_meta_get(db, META_LAST_BACKUP_S, raw, sizeof(raw), &found) != ERR_OK || !found) {
        return 0u;
    }
    uint64_t ts = 0;
    for (size_t i = 0; i < 8u; i++) {
        ts = (ts << 8u) | raw[i];
    }
    return ts;
}

static uint32_t hub_active_huddles(const Hub *hub) {
    uint32_t active = 0;
    if (hub->call.huddles == NULL) {
        return 0u;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (hub->call.huddles[i].is_active) {
            active++;
        }
    }
    return active;
}

static void hub_collect_fed_gauges(const Hub *hub, HubGauges *g) {
    uint32_t count = hub->config.fed_peer_count;
    if (count > HUB_METRICS_MAX_FED_PEERS) {
        count = HUB_METRICS_MAX_FED_PEERS;
    }
    g->fed_peer_count = count;
    for (uint32_t i = 0; i < count; i++) {
        snprintf(g->fed_peers[i].label, sizeof(g->fed_peers[i].label), "%s", hub->config.fed_peers[i].label);
        g->fed_peers[i].is_up = hub_fed_is_linked(hub, i);
    }
}

void hub_collect_gauges(Hub *hub, HubGauges *out) {
    HubGauges g = {0};
    int64_t now_mono = link_now_ms();
    g.uptime_seconds = (now_mono > hub->started_at_mono_ms) ? (uint64_t)((now_mono - hub->started_at_mono_ms) / 1000)
                                                            : 0u;
    PlatMemStats mem = {0};
    plat_mem_query(&mem);
    g.resident_memory_bytes = mem.has_rss ? mem.rss_bytes : 0u;
    g.connections_active = hub->conn_count;
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (hub->users[i].online_count > 0) {
            g.users_online++;
        }
    }
    g.users_total = hub->user_count;
    g.channels_total = hub->channel_count;
    g.huddles_active = hub_active_huddles(hub);
    g.segment_records = seglog_total_records(hub->seglog);
    g.segment_bytes = seglog_total_bytes(hub->seglog);
    g.sqlite_wal_bytes = hub_wal_bytes(hub->config.db_path);
    g.last_backup_unix = hub_last_backup_unix(hub->db);
    g.is_tls = hub->tls_ctx != NULL;
    int64_t cert_exp = tls_context_cert_expiry_unix(hub->tls_ctx);
    g.tls_cert_expiry_unix = (cert_exp > 0) ? (uint64_t)cert_exp : 0u;
    g.is_db_healthy = sdb_ping(hub->db) == ERR_OK &&
                      sdb_blob_totals(hub->db, &g.blob_files, &g.blob_bytes) == ERR_OK;
    g.is_segment_log_healthy = hub->seglog != NULL && hub->seg_dir[0] != '\0' &&
                               plat_dir_is_writable(hub->seg_dir);
    hub_collect_fed_gauges(hub, &g);
    uint64_t boot = hub->boot_segment_records;
    hub->ops.metrics.messages_stored_total = (g.segment_records > boot) ? g.segment_records - boot : 0u;
    *out = g;
}
