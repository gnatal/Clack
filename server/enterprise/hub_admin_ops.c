#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "enterprise/hub_rbac.h"
#include "enterprise/admin_api.h"
#include "enterprise/audit_log.h"
#include "enterprise/moderation_api.h"
#include "features/apps/apps_api.h"
#include "features/auth/auth_api.h"
#include "features/channels/channels_api.h"
#include "features/media/media_api.h"
#include "ops/ops_api.h"
#include "platform/plat_fs.h"
#include "enterprise/db_admin.h"
#include "enterprise/db_audit.h"
#include "enterprise/db_reports.h"
#include "storage/db_blobs.h"
#include "hub/hub_ctx.h"

static const char META_EMOJI_POLICY[] = "emoji_policy";
static const char META_DEFAULT_QUOTA[] = "default_quota";

#define HUB_REPORT_PAGE_BYTES (96u * 1024u)
#define HUB_MIB               (1024ull * 1024ull)
#define HUB_MAX_QUOTA_MIB     (1024u * 1024u)

static void hub_admin_fail(const AdminRequest *req, ProtoError error) {
    hub_admin_reply(req, (uint8_t)error, req->packet->data.admin.target_id, 0, str_make("", 0));
}

static void hub_admin_detail_u64(char *out, size_t cap, const char *label, uint64_t value) {
    snprintf(out, cap, "%s=%llu", label, (unsigned long long)value);
}

static int32_t hub_admin_target_channel(const AdminRequest *req) {
    int32_t ch = hub_find_channel_by_id(req->hub, req->packet->data.admin.target_id);
    if (ch < 0 || req->hub->channels[ch].is_dm || req->hub->channels[ch].is_group_dm ||
        req->hub->channels[ch].is_deleted) {
        hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
        return -1;
    }
    return ch;
}

static ErrCode hub_admin_channel_posting(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t ch = hub_admin_target_channel(req);
    uint32_t policy = req->packet->data.admin.value;
    if (ch < 0) {
        return ERR_OK;
    }
    if (policy > (uint32_t)PROTO_POST_MANAGERS_THREADS_OPEN) {
        hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
        return ERR_OK;
    }
    ErrCode err = sdb_set_channel_posting(hub->db, hub->channels[ch].id, (uint8_t)policy);
    if (err != ERR_OK) {
        return err;
    }
    hub->channels[ch].posting_policy = (ProtoPostingPolicy)policy;
    hub_announce_channel(hub, ch);
    char detail[32];
    hub_admin_detail_u64(detail, sizeof(detail), "policy", policy);
    hub_admin_audit(req, AUDIT_CHANNEL_POSTING, AUDIT_TARGET_CHANNEL, hub->channels[ch].id, str_from_cstr(detail));
    hub_admin_done(req);
    return ERR_OK;
}

static bool hub_manager_list_set(HubChannel *channel, uint64_t user_id, bool is_manager) {
    uint8_t n = channel->manager_count;
    uint8_t at = 0;
    while (at < n && channel->manager_ids[at] < user_id) {
        at++;
    }
    bool is_present = at < n && channel->manager_ids[at] == user_id;
    if (is_manager && !is_present) {
        if (n >= PROTO_MAX_CHANNEL_MANAGERS) {
            return false;
        }
        memmove(&channel->manager_ids[at + 1], &channel->manager_ids[at], (size_t)(n - at) * sizeof(uint64_t));
        channel->manager_ids[at] = user_id;
        channel->manager_count++;
    } else if (!is_manager && is_present) {
        memmove(&channel->manager_ids[at], &channel->manager_ids[at + 1], (size_t)(n - at - 1u) * sizeof(uint64_t));
        channel->manager_count--;
    }
    return true;
}

static ErrCode hub_admin_channel_manager(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t ch = hub_admin_target_channel(req);
    if (ch < 0) {
        return ERR_OK;
    }
    uint64_t user_id = req->packet->data.admin.target2_id;
    int32_t user = hub_find_user_by_id(hub, user_id);
    bool is_manager = req->packet->data.admin.value != 0;
    if (user < 0 || hub->users[user].is_remote || (is_manager && hub_user_is_guest(hub, user))) {
        hub_admin_fail(req, PROTO_ERR_NO_SUCH_USER);
        return ERR_OK;
    }
    HubChannel *channel = &hub->channels[ch];
    if (is_manager && !hub_is_channel_manager(channel, user_id) && channel->manager_count >= PROTO_MAX_CHANNEL_MANAGERS) {
        hub_admin_fail(req, PROTO_ERR_LIMIT_REACHED);
        return ERR_OK;
    }
    ErrCode err = sdb_set_channel_manager(hub->db, channel->id, user_id, is_manager);
    if (err != ERR_OK) {
        return err;
    }
    (void)hub_manager_list_set(channel, user_id, is_manager);
    hub_announce_channel(hub, ch);
    char detail[48];
    snprintf(detail, sizeof(detail), "%s user=%llu", is_manager ? "add" : "remove", (unsigned long long)user_id);
    hub_admin_audit(req, AUDIT_CHANNEL_MANAGER, AUDIT_TARGET_CHANNEL, channel->id, str_from_cstr(detail));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode hub_admin_channel_archive(const AdminRequest *req) {
    int32_t ch = hub_admin_target_channel(req);
    if (ch < 0) {
        return ERR_OK;
    }
    bool is_archived = req->packet->data.admin.value != 0;
    ErrCode err = hub_channel_set_archived(req->hub, ch, is_archived);
    if (err != ERR_OK) {
        return err;
    }
    hub_announce_channel(req->hub, ch);
    hub_admin_audit(req, AUDIT_CHANNEL_ARCHIVED, AUDIT_TARGET_CHANNEL, req->hub->channels[ch].id,
                    str_from_cstr(is_archived ? "archived" : "unarchived"));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode hub_admin_channel_delete(const AdminRequest *req) {
    Hub *hub = req->hub;
    int32_t ch = hub_admin_target_channel(req);
    if (ch < 0) {
        return ERR_OK;
    }
    bool is_default = hub->channels[ch].creator_id == 0 &&
                      str_equals(str_make(hub->channels[ch].name, hub->channels[ch].name_len),
                                 str_from_cstr(HUB_DEFAULT_CHANNEL));
    if (is_default || hub->channels[ch].is_shared) {
        hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
        return ERR_OK;
    }
    uint64_t channel_id = hub->channels[ch].id;
    ErrCode err = hub_channel_delete(hub, ch, req->actor_id);
    if (err != ERR_OK) {
        return err;
    }
    hub_admin_audit(req, AUDIT_CHANNEL_DELETED, AUDIT_TARGET_CHANNEL, channel_id, str_make("", 0));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode hub_admin_list_channels(const AdminRequest *req) {
    HubConn *conn = req->conn;
    conn->is_listing_directory = true;
    conn->is_admin_listing = true;
    conn->list_i = 0;
    conn->list_count = 0;
    hub_pump_directory(req->hub, conn);
    return ERR_OK;
}

static ErrCode hub_admin_emote(const AdminRequest *req, bool is_delete) {
    Hub *hub = req->hub;
    int32_t index = hub_find_emote_by_id(hub, req->packet->data.admin.target_id);
    if (index < 0) {
        hub_admin_fail(req, PROTO_ERR_UNKNOWN_EMOJI);
        return ERR_OK;
    }
    char detail[EMOJI_MAX_NAME_BYTES + 24];
    snprintf(detail, sizeof(detail), "%.*s", (int)hub->emoji.emotes[index].name_len, hub->emoji.emotes[index].name);
    uint64_t emote_id = hub->emoji.emotes[index].id;
    ErrCode err = is_delete ? hub_emote_delete(hub, index) : hub_emote_rename(hub, index, req->packet->data.admin.text);
    if (err == ERR_ALREADY_EXISTS || err == ERR_INVALID_ARG) {
        hub_admin_fail(req, (err == ERR_ALREADY_EXISTS) ? PROTO_ERR_EMOTE_EXISTS : PROTO_ERR_UNKNOWN_EMOJI);
        return ERR_OK;
    }
    if (err != ERR_OK) {
        return err;
    }
    hub_admin_audit(req, is_delete ? AUDIT_EMOTE_DELETED : AUDIT_EMOTE_RENAMED, AUDIT_TARGET_EMOTE, emote_id,
                    str_from_cstr(detail));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode hub_admin_emoji_policy(const AdminRequest *req) {
    Hub *hub = req->hub;
    uint32_t value = req->packet->data.admin.value;
    if (value > (uint32_t)PROTO_EMOJI_POLICY_ADMINS) {
        hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
        return ERR_OK;
    }
    uint8_t stored = (uint8_t)value;
    ErrCode err = sdb_meta_set(hub->db, META_EMOJI_POLICY, bytes_make(&stored, 1));
    if (err != ERR_OK) {
        return err;
    }
    hub->emoji.emoji_policy = (ProtoEmojiPolicy)value;
    hub_broadcast_workspace_info(hub);
    hub_admin_audit(req, AUDIT_EMOJI_POLICY, AUDIT_TARGET_WORKSPACE, 0,
                    str_from_cstr((value == 0) ? "everyone" : "admins"));
    hub_admin_done(req);
    return ERR_OK;
}

static void hub_retention_memory_set(Hub *hub, uint64_t channel_id, uint32_t days, bool is_clear) {
    for (uint32_t i = 0; i < hub->moderation.retention_rule_count; i++) {
        if (hub->moderation.retention_rules[i].channel_id != channel_id) {
            continue;
        }
        if (is_clear) {
            hub->moderation.retention_rules[i] = hub->moderation.retention_rules[hub->moderation.retention_rule_count - 1u];
            hub->moderation.retention_rule_count--;
        } else {
            hub->moderation.retention_rules[i].days = days;
        }
        return;
    }
    if (!is_clear && hub->moderation.retention_rule_count < HUB_MAX_CHANNELS) {
        hub->moderation.retention_rules[hub->moderation.retention_rule_count++] = (RetentionRule){.channel_id = channel_id, .days = days};
    }
}

static ErrCode hub_admin_set_retention(const AdminRequest *req) {
    Hub *hub = req->hub;
    uint64_t channel_id = req->packet->data.admin.target_id;
    uint32_t days = req->packet->data.admin.value;
    bool is_valid = days <= PROTO_MAX_RETENTION_DAYS || (channel_id != 0 && days == PROTO_RETENTION_KEEP_FOREVER);
    if (!is_valid || (channel_id != 0 && hub_admin_target_channel(req) < 0)) {
        if (!is_valid) {
            hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
        }
        return ERR_OK;
    }
    bool is_clear = channel_id != 0 && days == 0;
    ErrCode err = sdb_set_retention(hub->db, channel_id, days, is_clear);
    if (err != ERR_OK) {
        return err;
    }
    if (channel_id == 0) {
        hub->moderation.retention_default_days = days;
    } else {
        hub_retention_memory_set(hub, channel_id, days, is_clear);
    }
    char detail[32];
    hub_admin_detail_u64(detail, sizeof(detail), "days", days);
    hub_admin_audit(req, AUDIT_RETENTION_SET, (channel_id == 0) ? AUDIT_TARGET_WORKSPACE : AUDIT_TARGET_CHANNEL,
                    channel_id, str_from_cstr(detail));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode hub_admin_run_retention(const AdminRequest *req) {
    RetentionReport report = {0};
    ErrCode err = hub_run_retention(req->hub, &report);
    if (err == ERR_FORBIDDEN) {
        hub_admin_reply(req, (uint8_t)PROTO_ERR_FORBIDDEN, 0, 0, str_from_cstr("legal hold"));
        return ERR_OK;
    }
    if (err != ERR_OK) {
        LOG_ERROR("retention run failed: %s", err_str(err));
        hub_admin_fail(req, PROTO_ERR_BUSY);
        return ERR_OK;
    }
    char detail[96];
    snprintf(detail, sizeof(detail), "records=%llu blobs=%u", (unsigned long long)report.records_removed,
             (unsigned)report.blobs_removed);
    hub_admin_audit(req, AUDIT_RETENTION_RUN, AUDIT_TARGET_WORKSPACE, 0, str_from_cstr(detail));
    hub_admin_reply(req, HUB_ADMIN_OK, report.records_removed,
                    report.segment_bytes_removed + report.blob_bytes_removed, str_make("", 0));
    return ERR_OK;
}

static uint64_t hub_file_bytes(const char *path) {
    PlatStat st = {0};
    if (path == NULL || path[0] == ':' || plat_stat(path, &st) < 0 || st.st_size < 0) {
        return 0;
    }
    return (uint64_t)st.st_size;
}

static uint64_t hub_db_bytes(const Hub *hub) {
    char wal[HUB_MAX_PATH_BYTES + 8];
    uint64_t bytes = hub_file_bytes(hub->config.db_path);
    int n = snprintf(wal, sizeof(wal), "%s-wal", hub->config.db_path);
    if (n > 0 && (size_t)n < sizeof(wal)) {
        bytes += hub_file_bytes(wal);
    }
    return bytes;
}

static uint32_t hub_named_channel_count(const Hub *hub) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        const HubChannel *c = &hub->channels[i];
        n += (!c->is_dm && !c->is_group_dm && !c->is_deleted) ? 1u : 0u;
    }
    return n;
}

static void hub_admin_stats_health(Packet *p, const HubGauges *gauges) {
    p->data.admin_stats.has_health = true;
    p->data.admin_stats.health_flags =
        (uint8_t)((gauges->is_db_healthy ? PROTO_HEALTH_DB_OK : 0u) |
                  (gauges->is_segment_log_healthy ? PROTO_HEALTH_SEGLOG_OK : 0u) |
                  (gauges->is_tls ? PROTO_HEALTH_TLS_ON : 0u));
    p->data.admin_stats.users_online = gauges->users_online;
    p->data.admin_stats.connections_active = gauges->connections_active;
    p->data.admin_stats.huddles_active = gauges->huddles_active;
    p->data.admin_stats.uptime_seconds = gauges->uptime_seconds;
    p->data.admin_stats.resident_memory_bytes = gauges->resident_memory_bytes;
    p->data.admin_stats.sqlite_wal_bytes = gauges->sqlite_wal_bytes;
    p->data.admin_stats.last_backup_unix = gauges->last_backup_unix;
    p->data.admin_stats.tls_cert_expiry_unix = gauges->tls_cert_expiry_unix;
    uint32_t peer_n = gauges->fed_peer_count;
    if (peer_n > PROTO_MAX_FED_PEERS) {
        peer_n = PROTO_MAX_FED_PEERS;
    }
    p->data.admin_stats.fed_peer_count = (uint8_t)peer_n;
    for (uint32_t i = 0; i < peer_n; i++) {
        p->data.admin_stats.fed_peers[i].is_up = gauges->fed_peers[i].is_up;
        p->data.admin_stats.fed_peers[i].label = str_from_cstr(gauges->fed_peers[i].label);
    }
}

static ErrCode hub_admin_storage_stats(const AdminRequest *req) {
    Hub *hub = req->hub;
    HubGauges gauges = {0};
    hub_collect_gauges(hub, &gauges);
    uint64_t blob_files = 0;
    uint64_t blob_bytes = 0;
    uint32_t open_reports = 0;
    ErrCode err = sdb_blob_totals(hub->db, &blob_files, &blob_bytes);
    if (err == ERR_OK) {
        err = sdb_count_open_reports(hub->db, &open_reports);
    }
    if (err != ERR_OK) {
        return err;
    }
    Packet p = {0};
    p.type = PACKET_ADMIN_STATS;
    p.data.admin_stats.db_bytes = hub_db_bytes(hub);
    p.data.admin_stats.segment_bytes = gauges.segment_bytes;
    p.data.admin_stats.segment_records = gauges.segment_records;
    p.data.admin_stats.blob_bytes = blob_bytes;
    p.data.admin_stats.blob_files = (blob_files <= UINT32_MAX) ? (uint32_t)blob_files : UINT32_MAX;
    p.data.admin_stats.user_count = hub->user_count;
    p.data.admin_stats.channel_count = hub_named_channel_count(hub);
    p.data.admin_stats.default_quota_bytes = hub->config.user_byte_quota;
    p.data.admin_stats.retention_days = hub->moderation.retention_default_days;
    p.data.admin_stats.retention_rules = hub->moderation.retention_rule_count;
    p.data.admin_stats.emoji_policy = hub->emoji.emoji_policy;
    p.data.admin_stats.open_reports = open_reports;
    p.data.admin_stats.last_gc_at_ms = hub->moderation.last_gc_at_ms;
    p.data.admin_stats.last_gc_bytes = hub->moderation.last_gc_bytes;
    hub_admin_stats_health(&p, &gauges);
    hub_send(req->conn, &p);
    return ERR_OK;
}

static void hub_store_u64_be(uint8_t out[8], uint64_t v) {
    for (size_t i = 0; i < 8u; i++) {
        out[i] = (uint8_t)(v >> (56u - 8u * i));
    }
}

static ErrCode hub_admin_set_quota(const AdminRequest *req) {
    Hub *hub = req->hub;
    uint64_t user_id = req->packet->data.admin.target_id;
    uint32_t mib = req->packet->data.admin.value;
    if (mib > HUB_MAX_QUOTA_MIB) {
        hub_admin_fail(req, PROTO_ERR_LIMIT_REACHED);
        return ERR_OK;
    }
    uint64_t bytes = (uint64_t)mib * HUB_MIB;
    ErrCode err = ERR_OK;
    if (user_id == 0) {
        uint8_t stored[8];
        hub_store_u64_be(stored, bytes);
        err = sdb_meta_set(hub->db, META_DEFAULT_QUOTA, bytes_make(stored, sizeof(stored)));
        if (err == ERR_OK) {
            hub->config.user_byte_quota = (bytes > 0) ? bytes : HUB_DEFAULT_USER_BYTE_QUOTA;
        }
    } else {
        int32_t target = hub_find_user_by_id(hub, user_id);
        if (target < 0 || !rbac_can_act_on(req->actor_role, hub_user_role(hub, target))) {
            hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
            return ERR_OK;
        }
        err = sdb_set_user_quota(hub->db, user_id, bytes);
        if (err == ERR_OK) {
            hub->users[target].quota_bytes = bytes;
        }
    }
    if (err != ERR_OK) {
        return err;
    }
    char detail[32];
    hub_admin_detail_u64(detail, sizeof(detail), "mib", mib);
    hub_admin_audit(req, AUDIT_QUOTA_SET, (user_id == 0) ? AUDIT_TARGET_WORKSPACE : AUDIT_TARGET_USER, user_id,
                    str_from_cstr(detail));
    hub_admin_done(req);
    return ERR_OK;
}

typedef struct {
    const AdminRequest *req;
    uint32_t sent;
    uint64_t last_id;
} AuditPage;

static bool hub_admin_audit_row(const SdbAuditRow *row, void *userdata) {
    AuditPage *page = userdata;
    Packet p = {0};
    p.type = PACKET_ADMIN_AUDIT;
    p.data.admin_audit.entry_id = row->id;
    p.data.admin_audit.at_ms = row->at_ms;
    p.data.admin_audit.actor_id = row->actor_id;
    p.data.admin_audit.action = row->action;
    p.data.admin_audit.target_kind = row->target_kind;
    p.data.admin_audit.target_id = row->target_id;
    bool is_valid = proto_admin_text_is_valid(row->detail, PROTO_MAX_AUDIT_DETAIL_BYTES);
    p.data.admin_audit.detail = is_valid ? row->detail : str_make("", 0);
    memcpy(p.data.admin_audit.hash, row->hash, PROTO_AUDIT_HASH_BYTES);
    hub_send(page->req->conn, &p);
    page->sent++;
    page->last_id = row->id;
    return true;
}

static ErrCode hub_admin_audit_query(const AdminRequest *req) {
    uint32_t limit = req->packet->data.admin.value;
    if (limit == 0 || limit > HUB_AUDIT_PAGE_MAX) {
        limit = HUB_AUDIT_PAGE_MAX;
    }
    AuditPage page = {.req = req};
    ErrCode err = sdb_audit_visit_before(req->hub->db, req->packet->data.admin.target_id, limit, hub_admin_audit_row,
                                         &page);
    if (err != ERR_OK) {
        return err;
    }
    bool has_more = page.sent == limit && page.last_id > 1u;
    hub_admin_list_done(req, page.sent, has_more, page.last_id);
    return ERR_OK;
}

typedef struct {
    const AdminRequest *req;
    uint32_t sent;
    size_t bytes;
    uint64_t last_id;
    bool has_more;
} ReportPage;

static bool hub_admin_report_row(const SdbReport *row, void *userdata) {
    ReportPage *page = userdata;
    size_t cost = 128u + row->note.len + row->sealed.len;
    if (page->sent > 0 && (page->bytes + cost > HUB_REPORT_PAGE_BYTES || !hub_boot_has_room(page->req->conn))) {
        page->has_more = true;
        return false;
    }
    bool is_valid = row->reason >= PROTO_REPORT_SPAM && row->reason <= PROTO_REPORT_OTHER &&
                    row->status <= PROTO_REPORT_RESOLVED && row->sealed.len <= PROTO_MAX_REPORT_SEALED_BYTES &&
                    proto_admin_text_is_valid(row->note, PROTO_MAX_REPORT_NOTE_BYTES);
    page->last_id = row->id;
    if (!is_valid) {
        return true;
    }
    Packet p = {0};
    p.type = PACKET_ADMIN_REPORT;
    p.data.admin_report.report_id = row->id;
    p.data.admin_report.channel_id = row->channel_id;
    p.data.admin_report.message_id = row->message_id;
    p.data.admin_report.reporter_id = row->reporter_id;
    p.data.admin_report.author_id = row->author_id;
    p.data.admin_report.reason = (ProtoReportReason)row->reason;
    p.data.admin_report.status = (ProtoReportStatus)row->status;
    p.data.admin_report.created_at_ms = row->created_at_ms;
    p.data.admin_report.note = row->note;
    p.data.admin_report.sealed = row->sealed;
    hub_send(page->req->conn, &p);
    page->sent++;
    page->bytes += cost;
    return true;
}

static ErrCode hub_admin_report_list(const AdminRequest *req) {
    ReportPage page = {.req = req, .last_id = req->packet->data.admin.target_id};
    bool include_resolved = req->packet->data.admin.value != 0;
    ErrCode err = sdb_visit_reports(req->hub->db, include_resolved, req->packet->data.admin.target_id,
                                    HUB_ADMIN_PAGE, hub_admin_report_row, &page);
    if (err != ERR_OK) {
        return err;
    }
    hub_admin_list_done(req, page.sent, page.has_more, page.last_id);
    return ERR_OK;
}

static ErrCode hub_admin_apply_report(const AdminRequest *req, const SdbReport *report, ProtoReportAction action) {
    Hub *hub = req->hub;
    int32_t ch = hub_find_channel_by_id(hub, report->channel_id);
    int32_t author = hub_find_user_by_id(hub, report->author_id);
    switch (action) {
    case PROTO_REPORT_DISMISS:
        return ERR_OK;
    case PROTO_REPORT_DELETE_MESSAGE:
        return (ch >= 0) ? hub_moderate_remove_message(hub, ch, report->message_id, report->author_id, req->actor_id)
                         : ERR_OK;
    case PROTO_REPORT_WARN: {
        Packet warn = {0};
        warn.type = PACKET_MODERATION;
        warn.data.moderation.kind = PROTO_MODERATION_WARNING;
        warn.data.moderation.channel_id = report->channel_id;
        warn.data.moderation.message_id = report->message_id;
        warn.data.moderation.by_user_id = req->actor_id;
        warn.data.moderation.note = req->packet->data.admin.text;
        if (author >= 0) {
            hub_send_moderation(hub, author, &warn);
        }
        return ERR_OK;
    }
    case PROTO_REPORT_KICK:
        if (ch >= 0 && author >= 0 && hub_is_member(hub, author, ch) && !hub->channels[ch].is_dm &&
            !hub->channels[ch].is_group_dm) {
            return hub_remove_member(hub, ch, author, req->actor_id);
        }
        return ERR_OK;
    case PROTO_REPORT_BAN:
        return (author >= 0 && !hub->users[author].is_banned) ? hub_ban_user(hub, author, req->actor_id) : ERR_OK;
    }
    return ERR_INVALID_ARG;
}

static AuditAction hub_report_audit_action(ProtoReportAction action) {
    switch (action) {
    case PROTO_REPORT_DELETE_MESSAGE: return AUDIT_MESSAGE_REMOVED;
    case PROTO_REPORT_WARN:           return AUDIT_USER_WARNED;
    case PROTO_REPORT_KICK:           return AUDIT_USER_KICKED;
    case PROTO_REPORT_BAN:            return AUDIT_USER_DEACTIVATED;
    case PROTO_REPORT_DISMISS:        break;
    }
    return AUDIT_REPORT_RESOLVED;
}

static ErrCode hub_admin_report_resolve(const AdminRequest *req) {
    Hub *hub = req->hub;
    uint32_t value = req->packet->data.admin.value;
    SdbReport report = {0};
    bool found = false;
    ErrCode err = sdb_report_brief(hub->db, req->packet->data.admin.target_id, &found, &report);
    if (err != ERR_OK) {
        return err;
    }
    if (!found || report.status != PROTO_REPORT_OPEN || value < PROTO_REPORT_DISMISS || value > PROTO_REPORT_BAN) {
        hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
        return ERR_OK;
    }
    ProtoReportAction action = (ProtoReportAction)value;
    int32_t author = hub_find_user_by_id(hub, report.author_id);
    if (action == PROTO_REPORT_BAN &&
        (author < 0 || author == req->actor_index || !rbac_can_act_on(req->actor_role, hub_user_role(hub, author)))) {
        hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
        return ERR_OK;
    }
    err = hub_admin_apply_report(req, &report, action);
    if (err == ERR_OK) {
        err = sdb_resolve_report(hub->db, report.id, (uint8_t)action, req->actor_id, hub_wall_clock_ms());
    }
    if (err != ERR_OK) {
        return err;
    }
    char detail[48];
    snprintf(detail, sizeof(detail), "report=%llu action=%u", (unsigned long long)report.id, (unsigned)value);
    hub_admin_audit(req, hub_report_audit_action(action), AUDIT_TARGET_USER, report.author_id, str_from_cstr(detail));
    hub_admin_done(req);
    return ERR_OK;
}

static bool hub_group_exists(const Hub *hub, uint64_t group_id) {
    for (uint32_t i = 0; i < hub->account.user_group_count; i++) {
        if (hub->account.user_groups[i].id == group_id) {
            return true;
        }
    }
    return false;
}

static void hub_barrier_memory_set(Hub *hub, uint64_t a, uint64_t b, bool is_set) {
    for (uint32_t i = 0; i < hub->moderation.barrier_count; i++) {
        if (hub->moderation.barriers[i][0] == a && hub->moderation.barriers[i][1] == b) {
            if (!is_set) {
                hub->moderation.barriers[i][0] = hub->moderation.barriers[hub->moderation.barrier_count - 1u][0];
                hub->moderation.barriers[i][1] = hub->moderation.barriers[hub->moderation.barrier_count - 1u][1];
                hub->moderation.barrier_count--;
            }
            return;
        }
    }
    if (is_set && hub->moderation.barrier_count < HUB_MAX_BARRIERS) {
        hub->moderation.barriers[hub->moderation.barrier_count][0] = a;
        hub->moderation.barriers[hub->moderation.barrier_count][1] = b;
        hub->moderation.barrier_count++;
    }
}

static ErrCode hub_admin_barrier_set(const AdminRequest *req) {
    Hub *hub = req->hub;
    uint64_t x = req->packet->data.admin.target_id;
    uint64_t y = req->packet->data.admin.target2_id;
    uint64_t a = (x < y) ? x : y;
    uint64_t b = (x < y) ? y : x;
    bool is_set = req->packet->data.admin.value != 0;
    if (a == b || !hub_group_exists(hub, a) || !hub_group_exists(hub, b)) {
        hub_admin_fail(req, PROTO_ERR_FORBIDDEN);
        return ERR_OK;
    }
    if (is_set && hub->moderation.barrier_count >= HUB_MAX_BARRIERS) {
        hub_admin_fail(req, PROTO_ERR_LIMIT_REACHED);
        return ERR_OK;
    }
    ErrCode err = sdb_set_barrier(hub->db, a, b, is_set, hub_wall_clock_ms());
    if (err != ERR_OK) {
        return err;
    }
    hub_barrier_memory_set(hub, a, b, is_set);
    char detail[64];
    snprintf(detail, sizeof(detail), "%s %llu|%llu", is_set ? "set" : "clear", (unsigned long long)a,
             (unsigned long long)b);
    hub_admin_audit(req, AUDIT_BARRIER_SET, AUDIT_TARGET_GROUP, a, str_from_cstr(detail));
    hub_admin_done(req);
    return ERR_OK;
}

static ErrCode hub_admin_list_barriers(const AdminRequest *req) {
    Hub *hub = req->hub;
    for (uint32_t i = 0; i < hub->moderation.barrier_count; i++) {
        hub_admin_reply(req, HUB_ADMIN_OK, hub->moderation.barriers[i][0], hub->moderation.barriers[i][1], str_make("", 0));
    }
    hub_admin_list_done(req, hub->moderation.barrier_count, false, 0);
    return ERR_OK;
}

static ErrCode hub_admin_export(const AdminRequest *req) {
    uint64_t user_id = req->packet->data.admin.target_id;
    if (user_id != 0 && hub_find_user_by_id(req->hub, user_id) < 0) {
        hub_admin_fail(req, PROTO_ERR_NO_SUCH_USER);
        return ERR_OK;
    }
    char name[PROTO_MAX_ADMIN_TEXT_BYTES + 1];
    uint64_t bytes = 0;
    ErrCode err = hub_export_run(req->hub, user_id, name, sizeof(name), &bytes);
    if (err != ERR_OK) {
        LOG_ERROR("export failed: %s", err_str(err));
        hub_admin_fail(req, PROTO_ERR_BUSY);
        return ERR_OK;
    }
    hub_admin_audit(req, AUDIT_EXPORT, (user_id == 0) ? AUDIT_TARGET_WORKSPACE : AUDIT_TARGET_USER, user_id,
                    str_from_cstr(name));
    hub_admin_reply(req, HUB_ADMIN_OK, user_id, bytes, str_from_cstr(name));
    return ERR_OK;
}

ErrCode hub_admin_run_op(const AdminRequest *req) {
    switch (req->packet->data.admin.op) {
    case PROTO_ADMIN_CHANNEL_POSTING:  return hub_admin_channel_posting(req);
    case PROTO_ADMIN_CHANNEL_MANAGER:  return hub_admin_channel_manager(req);
    case PROTO_ADMIN_CHANNEL_ARCHIVE:  return hub_admin_channel_archive(req);
    case PROTO_ADMIN_CHANNEL_DELETE:   return hub_admin_channel_delete(req);
    case PROTO_ADMIN_LIST_CHANNELS:    return hub_admin_list_channels(req);
    case PROTO_ADMIN_EMOTE_DELETE:     return hub_admin_emote(req, true);
    case PROTO_ADMIN_EMOTE_RENAME:     return hub_admin_emote(req, false);
    case PROTO_ADMIN_SET_EMOJI_POLICY: return hub_admin_emoji_policy(req);
    case PROTO_ADMIN_SET_RETENTION:    return hub_admin_set_retention(req);
    case PROTO_ADMIN_AUDIT_QUERY:      return hub_admin_audit_query(req);
    case PROTO_ADMIN_REPORT_LIST:      return hub_admin_report_list(req);
    case PROTO_ADMIN_REPORT_RESOLVE:   return hub_admin_report_resolve(req);
    case PROTO_ADMIN_STORAGE_STATS:    return hub_admin_storage_stats(req);
    case PROTO_ADMIN_RUN_RETENTION:    return hub_admin_run_retention(req);
    case PROTO_ADMIN_EXPORT:           return hub_admin_export(req);
    case PROTO_ADMIN_SET_QUOTA:        return hub_admin_set_quota(req);
    case PROTO_ADMIN_BARRIER_SET:      return hub_admin_barrier_set(req);
    case PROTO_ADMIN_LIST_BARRIERS:    return hub_admin_list_barriers(req);
    case PROTO_ADMIN_BOT_CREATE:
    case PROTO_ADMIN_BOT_LIST:
    case PROTO_ADMIN_BOT_SCOPES:
    case PROTO_ADMIN_BOT_ROTATE:
    case PROTO_ADMIN_BOT_REVOKE:
    case PROTO_ADMIN_BOT_CHANNEL:
    case PROTO_ADMIN_WEBHOOK_CREATE:
    case PROTO_ADMIN_WEBHOOK_LIST:
    case PROTO_ADMIN_WEBHOOK_REVOKE:
    case PROTO_ADMIN_DELIVERY_LIST:
        return hub_admin_run_app_op(req);
    case PROTO_ADMIN_LIST_USERS:
    case PROTO_ADMIN_SET_ROLE:
    case PROTO_ADMIN_DEACTIVATE:
    case PROTO_ADMIN_REACTIVATE:
    case PROTO_ADMIN_RESET_CODE:
    case PROTO_ADMIN_REVOKE_SESSIONS:
        break;
    }
    return ERR_MALFORMED_PACKET;
}
