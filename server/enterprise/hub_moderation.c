#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "hub/hub_ctx.h"
#include "enterprise/audit_log.h"
#include "features/apps/apps_api.h"
#include "features/channels/channels_api.h"
#include "features/auth/auth_api.h"
#include "enterprise/admin_api.h"
#include "enterprise/moderation_api.h"
#include "enterprise/rbac.h"
#include "enterprise/db_admin.h"
#include "enterprise/db_reports.h"
#include "features/auth/db_sessions.h"
#include "features/messaging/db_messages.h"

static const char META_LAST_GC[] = "last_gc";

#define HUB_WARNING_BOOT_BATCH 32u

static bool hub_send_warning_live(Hub *hub, int32_t user_index, const Packet *p) {
    bool sent = false;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_authed(conn) && conn->user_index == user_index && conn->boot_phase == BOOT_DONE) {
            hub_send(conn, p);
            sent = true;
        }
    }
    return sent;
}

ErrCode hub_warn_user(Hub *hub, int32_t user_index, uint64_t channel_id, uint64_t message_id,
                      uint64_t by_user_id, StrSlice note) {
    if (user_index < 0 || channel_id == 0) {
        return ERR_OK;
    }
    Packet warn = {0};
    warn.type = PACKET_MODERATION;
    warn.data.moderation.kind = PROTO_MODERATION_WARNING;
    warn.data.moderation.channel_id = channel_id;
    warn.data.moderation.message_id = message_id;
    warn.data.moderation.by_user_id = by_user_id;
    warn.data.moderation.note = note;
    if (hub_send_warning_live(hub, user_index, &warn)) {
        return ERR_OK;
    }
    SdbWarning row = {
        .user_id = hub->users[user_index].id,
        .channel_id = channel_id,
        .message_id = message_id,
        .by_user_id = by_user_id,
        .note = note,
    };
    return sdb_insert_warning(hub->db, &row, hub_wall_clock_ms(), NULL);
}

typedef struct {
    HubConn *conn;
    uint32_t seen;
    uint64_t last_id;
    bool stopped_for_room;
} WarningBoot;

static bool hub_boot_warning_row(const SdbWarning *row, void *userdata) {
    WarningBoot *boot = userdata;
    if (!hub_boot_has_room(boot->conn)) {
        boot->stopped_for_room = true;
        return false;
    }
    boot->seen++;
    boot->last_id = row->id;
    if (row->channel_id == 0 || !proto_admin_text_is_valid(row->note, PROTO_MAX_REPORT_NOTE_BYTES)) {
        return true;
    }
    Packet p = {0};
    p.type = PACKET_MODERATION;
    p.data.moderation.kind = PROTO_MODERATION_WARNING;
    p.data.moderation.channel_id = row->channel_id;
    p.data.moderation.message_id = row->message_id;
    p.data.moderation.by_user_id = row->by_user_id;
    p.data.moderation.note = row->note;
    hub_send(boot->conn, &p);
    return true;
}

void hub_boot_warnings(Hub *hub, HubConn *conn) {
    uint64_t user_id = hub->users[conn->user_index].id;
    while (hub_boot_has_room(conn)) {
        WarningBoot boot = {.conn = conn, .last_id = conn->boot_after_id};
        ErrCode err = sdb_visit_warnings(hub->db, user_id, conn->boot_after_id, HUB_WARNING_BOOT_BATCH,
                                         hub_boot_warning_row, &boot);
        if (boot.last_id > conn->boot_after_id) {
            conn->boot_after_id = boot.last_id;
            if (sdb_delete_warnings_up_to(hub->db, user_id, boot.last_id) != ERR_OK) {
                LOG_WARN("could not clear delivered moderation warnings");
            }
        }
        if (err != ERR_OK) {
            LOG_WARN("could not load pending moderation warnings: %s", err_str(err));
            conn->boot_phase = BOOT_DONE;
            return;
        }
        if (boot.stopped_for_room) {
            return;
        }
        if (boot.seen < HUB_WARNING_BOOT_BATCH) {
            conn->boot_phase = BOOT_DONE;
            return;
        }
    }
}

static void hub_send_to_admins(Hub *hub, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (conn->user_index >= 0 && !conn->should_close && !conn->is_data && !conn->is_fed &&
            hub_user_is_admin(hub, conn->user_index)) {
            hub_send(conn, p);
        }
    }
}

typedef struct {
    uint64_t message_id;
    uint64_t author_id;
    bool is_found;
} MessageLookup;

static bool hub_find_message_visit(const SegRecordView *rec, void *userdata) {
    MessageLookup *lookup = userdata;
    if (rec->message_id == lookup->message_id) {
        lookup->author_id = rec->author_id;
        lookup->is_found = true;
    }
    return false;
}

static ErrCode hub_message_author(Hub *hub, uint64_t channel_id, uint64_t message_id, bool *out_found,
                                  uint64_t *out_author_id) {
    MessageLookup lookup = {.message_id = message_id};
    ErrCode err = seglog_visit_after(hub->seglog, channel_id, message_id - 1u, 1u, hub_find_message_visit, &lookup);
    *out_found = lookup.is_found;
    *out_author_id = lookup.author_id;
    return err;
}

static void hub_report_reply(HubConn *conn, uint8_t error, uint64_t report_id) {
    Packet p = {0};
    p.type = PACKET_ADMIN_RESULT;
    p.data.admin_result.op = 0;
    p.data.admin_result.error = error;
    p.data.admin_result.target_id = report_id;
    hub_send(conn, &p);
}

static void hub_report_announce(Hub *hub, const SdbReport *report, uint64_t report_id, int64_t now_ms) {
    Packet p = {0};
    p.type = PACKET_ADMIN_REPORT;
    p.data.admin_report.report_id = report_id;
    p.data.admin_report.channel_id = report->channel_id;
    p.data.admin_report.message_id = report->message_id;
    p.data.admin_report.reporter_id = report->reporter_id;
    p.data.admin_report.author_id = report->author_id;
    p.data.admin_report.reason = (ProtoReportReason)report->reason;
    p.data.admin_report.status = PROTO_REPORT_OPEN;
    p.data.admin_report.created_at_ms = now_ms;
    p.data.admin_report.note = report->note;
    p.data.admin_report.sealed = report->sealed;
    hub_send_to_admins(hub, &p);
}

ErrCode hub_handle_report_message(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.report_message.channel_id;
    uint64_t message_id = p->data.report_message.message_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    bool is_found = false;
    uint64_t author_id = 0;
    ErrCode err = hub_message_author(hub, channel_id, message_id, &is_found, &author_id);
    if (err != ERR_OK || !is_found) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    SdbReport report = {
        .channel_id = channel_id,
        .message_id = message_id,
        .reporter_id = hub->users[conn->user_index].id,
        .author_id = author_id,
        .reason = (uint8_t)p->data.report_message.reason,
        .note = p->data.report_message.note,
        .sealed = p->data.report_message.sealed,
    };
    int64_t now = hub_wall_clock_ms();
    uint64_t report_id = 0;
    err = sdb_insert_report(hub->db, &report, now, &report_id);
    if (err == ERR_ALREADY_EXISTS) {
        hub_report_reply(conn, (uint8_t)PROTO_ERR_LIMIT_REACHED, 0);
        return ERR_OK;
    }
    if (err != ERR_OK) {
        return err;
    }
    hub_audit(hub, report.reporter_id, AUDIT_REPORT_FILED, AUDIT_TARGET_MESSAGE, message_id, str_make("", 0));
    hub_report_announce(hub, &report, report_id, now);
    hub_report_reply(conn, 0u, report_id);
    return ERR_OK;
}

ErrCode hub_moderate_remove_message(Hub *hub, int32_t channel_index, uint64_t message_id, uint64_t author_id,
                                    uint64_t by_user_id) {
    uint64_t channel_id = hub->channels[channel_index].id;
    if (!seglog_has_message(hub->seglog, channel_id, message_id)) {
        return ERR_OK;
    }
    ErrCode err = sdb_redact_message(hub->db, channel_id, message_id, author_id);
    if (err != ERR_OK) {
        return err;
    }
    Packet p = {0};
    p.type = PACKET_MODERATION;
    p.data.moderation.kind = PROTO_MODERATION_MESSAGE_REMOVED;
    p.data.moderation.channel_id = channel_id;
    p.data.moderation.message_id = message_id;
    p.data.moderation.by_user_id = by_user_id;
    hub_send_to_members(hub, channel_index, &p);
    return ERR_OK;
}

static ErrCode hub_ban_leave_channels(Hub *hub, int32_t user_index, uint64_t by_user_id) {
    for (uint32_t c = 0; c < hub->channel_count; c++) {
        int32_t ch = (int32_t)c;
        const HubChannel *channel = &hub->channels[c];
        if (channel->is_deleted || channel->is_dm || !hub_is_member(hub, user_index, ch)) {
            continue;
        }
        ErrCode err = channel->is_group_dm ? hub_note_departure(hub, ch)
                                           : hub_remove_member(hub, ch, user_index, by_user_id);
        if (err != ERR_OK) {
            return err;
        }
    }
    return ERR_OK;
}

ErrCode hub_ban_user(Hub *hub, int32_t user_index, uint64_t by_user_id) {
    HubUser *user = &hub->users[user_index];
    if (user->is_banned) {
        return ERR_OK;
    }
    ErrCode err = sdb_set_user_banned(hub->db, user->id, hub_wall_clock_ms());
    if (err == ERR_OK) {
        err = sdb_delete_user_sessions(hub->db, user->id);
    }
    if (err != ERR_OK) {
        return err;
    }
    user->is_banned = true;
    hub_close_user_conns(hub, user_index, NULL);
    hub_apps_on_user_disabled(hub, user_index);
    err = hub_ban_leave_channels(hub, user_index, by_user_id);
    Packet announce = hub_user_packet(user);
    hub_broadcast_about(hub, user_index, &announce);
    LOG_INFO("user id %llu was deactivated by an admin", (unsigned long long)user->id);
    return err;
}

ErrCode hub_unban_user(Hub *hub, int32_t user_index) {
    HubUser *user = &hub->users[user_index];
    if (!user->is_banned) {
        return ERR_OK;
    }
    ErrCode err = sdb_set_user_banned(hub->db, user->id, 0);
    if (err != ERR_OK) {
        return err;
    }
    user->is_banned = false;
    int32_t general = hub_find_channel_by_name(hub, str_from_cstr(HUB_DEFAULT_CHANNEL));
    if (general >= 0 && user->guest_kind == PROTO_GUEST_NONE && !hub_is_member(hub, user_index, general)) {
        err = hub_join_member(hub, general, user_index);
    }
    Packet announce = hub_user_packet(user);
    hub_broadcast_about(hub, user_index, &announce);
    return err;
}

static bool hub_group_has(const HubUserGroup *group, uint64_t user_id) {
    uint32_t lo = 0;
    uint32_t hi = group->member_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (group->member_ids[mid] < user_id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo < group->member_count && group->member_ids[lo] == user_id;
}

static const HubUserGroup *hub_group_by_id(const Hub *hub, uint64_t group_id) {
    for (uint32_t i = 0; i < hub->account.user_group_count; i++) {
        if (hub->account.user_groups[i].id == group_id) {
            return &hub->account.user_groups[i];
        }
    }
    return NULL;
}

bool hub_barrier_blocks(const Hub *hub, int32_t a_index, int32_t b_index) {
    if (hub->moderation.barrier_count == 0 || a_index < 0 || b_index < 0 || a_index == b_index) {
        return false;
    }
    uint64_t a = hub->users[a_index].id;
    uint64_t b = hub->users[b_index].id;
    for (uint32_t i = 0; i < hub->moderation.barrier_count; i++) {
        const HubUserGroup *x = hub_group_by_id(hub, hub->moderation.barriers[i][0]);
        const HubUserGroup *y = hub_group_by_id(hub, hub->moderation.barriers[i][1]);
        if (x == NULL || y == NULL) {
            continue;
        }
        if ((hub_group_has(x, a) && hub_group_has(y, b)) || (hub_group_has(x, b) && hub_group_has(y, a))) {
            return true;
        }
    }
    return false;
}

bool hub_barrier_blocks_channel(const Hub *hub, int32_t channel_index, int32_t user_index) {
    if (hub->moderation.barrier_count == 0) {
        return false;
    }
    for (uint32_t u = 0; u < hub->user_count; u++) {
        int32_t other = (int32_t)u;
        if (other != user_index && hub_is_member(hub, other, channel_index) &&
            hub_barrier_blocks(hub, user_index, other)) {
            return true;
        }
    }
    return false;
}

static bool hub_post_is_barred(const Hub *hub, int32_t user_index, int32_t channel_index) {
    const HubChannel *channel = &hub->channels[channel_index];
    return (channel->is_dm || channel->is_group_dm) && hub_barrier_blocks_channel(hub, channel_index, user_index);
}

static bool hub_post_is_allowed_by_policy(const Hub *hub, int32_t user_index, int32_t channel_index,
                                          bool is_thread_reply) {
    const HubChannel *channel = &hub->channels[channel_index];
    if (channel->is_dm || channel->is_group_dm || channel->posting_policy == PROTO_POST_EVERYONE) {
        return true;
    }
    uint64_t user_id = hub->users[user_index].id;
    return rbac_can_post(channel->posting_policy, hub_user_role(hub, user_index),
                         hub_is_channel_manager(channel, user_id), channel->creator_id == user_id, is_thread_reply);
}

bool hub_user_may_post(const Hub *hub, int32_t user_index, int32_t channel_index, bool is_thread_reply) {
    if (hub->users[user_index].is_banned) {
        return false;
    }
    return !hub_post_is_barred(hub, user_index, channel_index) &&
           hub_post_is_allowed_by_policy(hub, user_index, channel_index, is_thread_reply);
}

bool hub_refuse_if_cannot_post(Hub *hub, HubConn *conn, int32_t channel_index, bool is_thread_reply) {
    uint64_t channel_id = hub->channels[channel_index].id;
    if (hub_post_is_barred(hub, conn->user_index, channel_index)) {
        hub_send_error(conn, PROTO_ERR_INFO_BARRIER, channel_id);
        return true;
    }
    if (!hub_post_is_allowed_by_policy(hub, conn->user_index, channel_index, is_thread_reply)) {
        hub_send_error(conn, PROTO_ERR_POSTING_RESTRICTED, channel_id);
        return true;
    }
    return false;
}

static void hub_retention_on_record(uint64_t author_id, uint64_t bytes, void *ctx) {
    Hub *hub = ctx;
    int32_t index = hub_find_user_by_id(hub, author_id);
    if (index >= 0) {
        HubUser *user = &hub->users[index];
        user->stored_bytes = (user->stored_bytes > bytes) ? user->stored_bytes - bytes : 0u;
    }
}

static void hub_retention_on_blob(const uint64_t *owner_ids, size_t owner_count, uint64_t size, void *ctx) {
    for (size_t i = 0; i < owner_count; i++) {
        hub_retention_on_record(owner_ids[i], size, ctx);
    }
}

static void hub_store_last_gc(Hub *hub) {
    uint8_t stored[16];
    uint64_t at = (uint64_t)hub->moderation.last_gc_at_ms;
    for (size_t i = 0; i < 8u; i++) {
        stored[i] = (uint8_t)(at >> (56u - 8u * i));
        stored[8u + i] = (uint8_t)(hub->moderation.last_gc_bytes >> (56u - 8u * i));
    }
    if (sdb_meta_set(hub->db, META_LAST_GC, bytes_make(stored, sizeof(stored))) != ERR_OK) {
        LOG_WARN("could not record the retention run");
    }
}

ErrCode hub_run_retention(Hub *hub, RetentionReport *out_report) {
    memset(out_report, 0, sizeof(*out_report));
    if ((hub->config.compliance_flags & PROTO_COMPLIANCE_LEGAL_HOLD) != 0) {
        return ERR_FORBIDDEN;
    }
    RetentionJob job = {
        .db = hub->db,
        .seglog = hub->seglog,
        .blobs = hub->blobs,
        .now_ms = hub_wall_clock_ms(),
        .default_days = hub->moderation.retention_default_days,
        .rules = hub->moderation.retention_rules,
        .rule_count = hub->moderation.retention_rule_count,
        .on_record_removed = hub_retention_on_record,
        .on_blob_removed = hub_retention_on_blob,
        .ctx = hub,
    };
    ErrCode err = retention_run(&job, out_report);
    hub->moderation.last_gc_at_ms = job.now_ms;
    hub->moderation.last_gc_bytes = out_report->segment_bytes_removed + out_report->blob_bytes_removed;
    hub_store_last_gc(hub);
    LOG_INFO("retention: %llu records, %u blobs reclaimed (%llu bytes)",
             (unsigned long long)out_report->records_removed, (unsigned)out_report->blobs_removed,
             (unsigned long long)hub->moderation.last_gc_bytes);
    return err;
}

void hub_retention_tick(Hub *hub, int64_t now_wall_ms) {
    if (now_wall_ms < hub->moderation.next_retention_wall_ms) {
        return;
    }
    hub->moderation.next_retention_wall_ms = now_wall_ms + HUB_RETENTION_INTERVAL_MS;
    RetentionReport report = {0};
    ErrCode err = hub_run_retention(hub, &report);
    if (err != ERR_OK && err != ERR_FORBIDDEN) {
        LOG_ERROR("automatic retention run failed: %s", err_str(err));
    }
    if (err == ERR_OK && (report.records_removed > 0 || report.blobs_removed > 0)) {
        char detail[64];
        snprintf(detail, sizeof(detail), "auto records=%llu blobs=%u", (unsigned long long)report.records_removed,
                 (unsigned)report.blobs_removed);
        hub_audit(hub, 0, AUDIT_RETENTION_RUN, AUDIT_TARGET_WORKSPACE, 0, str_from_cstr(detail));
    }
}
