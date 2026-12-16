// Self-hosting operations (Part 13): workspace identity, native TLS 1.3,
// live reload (SIGHUP), certificate renewal pick-up and health gauges.

#include <stdatomic.h>
#include <string.h>

#include "core/log.h"
#include "hub_internal.h"
#include "platform/plat_fs.h"
#include "platform/plat_net.h"

// ===========================================================================
// TLS
// ===========================================================================

static bool hub_live_has_tls(const HubLiveSettings *live) {
    return live->tls_cert_path[0] != '\0' || live->tls_key_path[0] != '\0';
}

static int64_t hub_file_mtime_s(const char *path) {
    PlatStat st;
    return (plat_stat(path, &st) == 0) ? (int64_t)st.st_mtime : -1;
}

// A fresh server context from the configured files. Both paths or neither:
// half a TLS configuration is a mistake, never a reason to go plaintext.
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

// Swaps in a new context. Open connections keep the old one (OpenSSL
// reference-counts it), so a renewal never drops anyone.
static ErrCode hub_install_tls(Hub *hub, const HubLiveSettings *live) {
    TlsContext *fresh = NULL;
    ErrCode err = hub_load_tls(live, &fresh);
    if (err != ERR_OK) {
        return err;
    }
    bool was_tls = hub->tls_ctx != NULL;
    if (was_tls != (fresh != NULL) && hub->listen_fd >= 0) {
        // Turning TLS on or off under live clients would strand them.
        LOG_WARN("tls: enabling or disabling TLS needs a restart; keeping the current mode");
        tls_context_destroy(&fresh);
        return ERR_CONFIG;
    }
    tls_context_destroy(&hub->tls_ctx);
    hub->tls_ctx = fresh;
    if (fresh != NULL) {
        hub->tls_cert_mtime_s = hub_file_mtime_s(live->tls_cert_path);
        hub->tls_key_mtime_s = hub_file_mtime_s(live->tls_key_path);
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
    hub->next_maintenance_ms = link_now_ms() + HUB_MAINTENANCE_INTERVAL_MS;
    return hub_install_tls(hub, &hub->config.live);
}

// ===========================================================================
// Live reload
// ===========================================================================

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
    ErrCode tls_err = hub_install_tls(hub, settings);  // Re-reads renewed files too.
    HubLiveSettings next = *settings;
    if (tls_err != ERR_OK) {
        // Keep serving with the certificate that works.
        memcpy(next.tls_cert_path, hub->config.live.tls_cert_path, sizeof(next.tls_cert_path));
        memcpy(next.tls_key_path, hub->config.live.tls_key_path, sizeof(next.tls_key_path));
    }
    if (next.register_rate.burst == 0 || next.register_rate.per_second == 0) {
        next.register_rate = (RateLimit){.burst = HUB_REGISTER_BURST, .per_second = HUB_REGISTER_PER_SECOND};
    }
    hub->config.live = next;
    // Existing buckets keep their tokens; the new limits apply from the next refill.
    LOG_INFO("settings applied: registration=%s, %u posts/s (burst %u), %u handle suffix(es)",
             hub_registration_name(next.registration), (unsigned)next.user_rate.per_second,
             (unsigned)next.user_rate.burst, (unsigned)next.handle_suffix_count);
    return tls_err;
}

void hub_request_reload(Hub *hub) {
    // Only an atomic store and write(2) / send(): async-signal-safe.
    atomic_store(&hub->should_reload, true);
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
        hub->metrics.config_reloads_total++;
    }
}

// Certificate renewal (e.g. Caddy or certbot rewrote the files): reload when
// either file's modification time changed. Checked once a minute.
void hub_maintenance(Hub *hub, int64_t now_ms) {
    if (now_ms < hub->next_maintenance_ms) {
        return;
    }
    hub->next_maintenance_ms = now_ms + HUB_MAINTENANCE_INTERVAL_MS;
    hub_retention_tick(hub, hub_wall_clock_ms());  // Part 21: retention + blob GC.
    if (hub->tls_ctx == NULL) {
        return;
    }
    int64_t cert_mtime = hub_file_mtime_s(hub->config.live.tls_cert_path);
    int64_t key_mtime = hub_file_mtime_s(hub->config.live.tls_key_path);
    bool has_changed = cert_mtime != hub->tls_cert_mtime_s || key_mtime != hub->tls_key_mtime_s;
    if (has_changed && cert_mtime >= 0 && key_mtime >= 0) {
        LOG_INFO("tls: certificate files changed on disk; reloading");
        HubLiveSettings same = hub->config.live;
        (void)hub_install_tls(hub, &same);
    }
}

// ===========================================================================
// Accessors and gauges
// ===========================================================================

uint16_t hub_admin_port(const Hub *hub) {
    return (hub != NULL && hub->admin_fd >= 0) ? hub->admin_port : 0u;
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

void hub_collect_gauges(Hub *hub, HubGauges *out) {
    HubGauges g = {0};
    g.connections_active = hub->conn_count;
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (hub->users[i].online_count > 0) {
            g.users_online++;
        }
    }
    g.users_total = hub->user_count;
    g.channels_total = hub->channel_count;
    g.segment_records = seglog_total_records(hub->seglog);
    g.segment_bytes = seglog_total_bytes(hub->seglog);
    g.is_tls = hub->tls_ctx != NULL;
    g.is_db_healthy = sdb_ping(hub->db) == ERR_OK &&
                      sdb_blob_totals(hub->db, &g.blob_files, &g.blob_bytes) == ERR_OK;
    // The log is healthy when its directory is still there and writable.
    g.is_segment_log_healthy = hub->seglog != NULL && hub->seg_dir[0] != '\0' &&
                               plat_dir_is_writable(hub->seg_dir);
    uint64_t boot = hub->boot_segment_records;
    hub->metrics.messages_stored_total = (g.segment_records > boot) ? g.segment_records - boot : 0u;
    *out = g;
}
