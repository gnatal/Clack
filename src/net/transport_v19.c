#include <stdlib.h>
#include <string.h>

#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "net/transport_internal.h"

static void v19_copy(char *out, size_t cap, StrSlice text) {
    size_t len = (text.len < cap) ? text.len : cap - 1u;
    if (len > 0) {
        memcpy(out, text.ptr, len);
    }
    out[len] = '\0';
}

ErrCode net_command_make_admin(ProtoAdminOp op, uint64_t target_id, uint64_t target2_id, uint32_t value,
                               StrSlice text, NetCommand *out_cmd) {
    if (out_cmd == NULL || (uint32_t)op < (uint32_t)PROTO_ADMIN_LIST_USERS ||
        (uint32_t)op > (uint32_t)PROTO_ADMIN_OP_MAX || !proto_admin_text_is_valid(text, PROTO_MAX_ADMIN_TEXT_BYTES)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {.type = NET_CMD_ADMIN};
    cmd.data.admin.op = op;
    cmd.data.admin.target_id = target_id;
    cmd.data.admin.target2_id = target2_id;
    cmd.data.admin.value = value;
    v19_copy(cmd.data.admin.text, sizeof(cmd.data.admin.text), text);
    *out_cmd = cmd;
    return ERR_OK;
}

ErrCode net_command_make_report(uint64_t channel_id, uint64_t message_id, ProtoReportReason reason, StrSlice note,
                                ByteSlice sealed, NetCommand *out_cmd) {
    bool is_reason_known = (uint32_t)reason >= (uint32_t)PROTO_REPORT_SPAM &&
                           (uint32_t)reason <= (uint32_t)PROTO_REPORT_OTHER;
    if (out_cmd == NULL || channel_id == 0 || message_id == 0 || !is_reason_known ||
        !proto_admin_text_is_valid(note, PROTO_MAX_REPORT_NOTE_BYTES) ||
        sealed.len > PROTO_MAX_REPORT_SEALED_BYTES || (sealed.len > 0 && sealed.ptr == NULL)) {
        return ERR_INVALID_ARG;
    }
    NetCommand cmd = {.type = NET_CMD_REPORT_MESSAGE};
    cmd.data.report_message.channel_id = channel_id;
    cmd.data.report_message.message_id = message_id;
    cmd.data.report_message.reason = reason;
    v19_copy(cmd.data.report_message.note, sizeof(cmd.data.report_message.note), note);
    if (sealed.len > 0) {
        cmd.data.report_message.sealed = malloc(sealed.len);
        if (cmd.data.report_message.sealed == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(cmd.data.report_message.sealed, sealed.ptr, sealed.len);
        cmd.data.report_message.sealed_len = sealed.len;
    }
    *out_cmd = cmd;
    return ERR_OK;
}

void net_v19_command_to_packet(const NetCommand *cmd, Packet *p) {
    if (cmd->type == NET_CMD_ADMIN) {
        p->type = PACKET_ADMIN;
        p->data.admin.op = cmd->data.admin.op;
        p->data.admin.target_id = cmd->data.admin.target_id;
        p->data.admin.target2_id = cmd->data.admin.target2_id;
        p->data.admin.value = cmd->data.admin.value;
        p->data.admin.text = str_from_cstr(cmd->data.admin.text);
        return;
    }
    p->type = PACKET_REPORT_MESSAGE;
    p->data.report_message.channel_id = cmd->data.report_message.channel_id;
    p->data.report_message.message_id = cmd->data.report_message.message_id;
    p->data.report_message.reason = cmd->data.report_message.reason;
    p->data.report_message.note = str_from_cstr(cmd->data.report_message.note);
    p->data.report_message.sealed =
        bytes_make(cmd->data.report_message.sealed, cmd->data.report_message.sealed_len);
}

void net_v19_command_release(NetCommand *cmd) {
    if (cmd->type == NET_CMD_REPORT_MESSAGE) {
        if (cmd->data.report_message.sealed != NULL) {
            crypto_wipe(cmd->data.report_message.sealed, cmd->data.report_message.sealed_len);
        }
        free(cmd->data.report_message.sealed);
        cmd->data.report_message.sealed = NULL;
        cmd->data.report_message.sealed_len = 0;
    }
}

void net_v19_fill_channel(const Packet *p, NetEvent *evt) {
    evt->data.channel.posting_policy = p->data.channel.posting_policy;
    evt->data.channel.manager_count = p->data.channel.manager_count;
    memcpy(evt->data.channel.manager_ids, p->data.channel.manager_ids,
           sizeof(uint64_t) * p->data.channel.manager_count);
}

void net_v19_fill_workspace(const Transport *t, const Packet *p, NetEvent *evt) {
    evt->data.workspace_info.compliance_flags = p->data.workspace_info.compliance_flags;
    evt->data.workspace_info.policy_issued_at_ms = p->data.workspace_info.policy_issued_at_ms;
    evt->data.workspace_info.emoji_policy = p->data.workspace_info.emoji_policy;
    evt->data.workspace_info.is_policy_verified = false;
    if (t->creds.has_pinned_identity) {
        uint8_t signed_bytes[PROTO_POLICY_SIGNED_MAX_BYTES];
        size_t len = 0;
        ErrCode err = proto_policy_signed_bytes(t->creds.pinned_identity, p->data.workspace_info.name,
                                                p->data.workspace_info.compliance_flags,
                                                p->data.workspace_info.policy_issued_at_ms, signed_bytes,
                                                sizeof(signed_bytes), &len);
        evt->data.workspace_info.is_policy_verified =
            err == ERR_OK &&
            auth_policy_verify(t->creds.pinned_identity, signed_bytes, len, p->data.workspace_info.policy_signature);
    }
    evt->data.workspace_info.has_sso = p->data.workspace_info.has_sso;
    if (p->data.workspace_info.has_sso) {
        v19_copy(evt->data.workspace_info.sso_authorize_url, sizeof(evt->data.workspace_info.sso_authorize_url),
                 p->data.workspace_info.sso_authorize_url);
        v19_copy(evt->data.workspace_info.sso_token_url, sizeof(evt->data.workspace_info.sso_token_url),
                 p->data.workspace_info.sso_token_url);
        v19_copy(evt->data.workspace_info.sso_client_id, sizeof(evt->data.workspace_info.sso_client_id),
                 p->data.workspace_info.sso_client_id);
    }
}

static ErrCode net_v19_on_report(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_ADMIN_REPORT;
    evt->data.admin_report.report_id = p->data.admin_report.report_id;
    evt->data.admin_report.channel_id = p->data.admin_report.channel_id;
    evt->data.admin_report.message_id = p->data.admin_report.message_id;
    evt->data.admin_report.reporter_id = p->data.admin_report.reporter_id;
    evt->data.admin_report.author_id = p->data.admin_report.author_id;
    evt->data.admin_report.reason = p->data.admin_report.reason;
    evt->data.admin_report.status = p->data.admin_report.status;
    evt->data.admin_report.created_at_ms = p->data.admin_report.created_at_ms;
    v19_copy(evt->data.admin_report.note, sizeof(evt->data.admin_report.note), p->data.admin_report.note);
    if (p->data.admin_report.sealed.len > 0) {
        evt->data.admin_report.sealed = malloc(p->data.admin_report.sealed.len);
        if (evt->data.admin_report.sealed == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(evt->data.admin_report.sealed, p->data.admin_report.sealed.ptr, p->data.admin_report.sealed.len);
        evt->data.admin_report.sealed_len = p->data.admin_report.sealed.len;
    }
    return ERR_OK;
}

static void net_v19_on_stats(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_ADMIN_STATS;
    evt->data.admin_stats.db_bytes = p->data.admin_stats.db_bytes;
    evt->data.admin_stats.segment_bytes = p->data.admin_stats.segment_bytes;
    evt->data.admin_stats.segment_records = p->data.admin_stats.segment_records;
    evt->data.admin_stats.blob_bytes = p->data.admin_stats.blob_bytes;
    evt->data.admin_stats.blob_files = p->data.admin_stats.blob_files;
    evt->data.admin_stats.user_count = p->data.admin_stats.user_count;
    evt->data.admin_stats.channel_count = p->data.admin_stats.channel_count;
    evt->data.admin_stats.default_quota_bytes = p->data.admin_stats.default_quota_bytes;
    evt->data.admin_stats.retention_days = p->data.admin_stats.retention_days;
    evt->data.admin_stats.retention_rules = p->data.admin_stats.retention_rules;
    evt->data.admin_stats.emoji_policy = p->data.admin_stats.emoji_policy;
    evt->data.admin_stats.open_reports = p->data.admin_stats.open_reports;
    evt->data.admin_stats.last_gc_at_ms = p->data.admin_stats.last_gc_at_ms;
    evt->data.admin_stats.last_gc_bytes = p->data.admin_stats.last_gc_bytes;
    evt->data.admin_stats.has_health = p->data.admin_stats.has_health;
    if (!p->data.admin_stats.has_health) {
        return;
    }
    evt->data.admin_stats.health_flags = p->data.admin_stats.health_flags;
    evt->data.admin_stats.users_online = p->data.admin_stats.users_online;
    evt->data.admin_stats.connections_active = p->data.admin_stats.connections_active;
    evt->data.admin_stats.huddles_active = p->data.admin_stats.huddles_active;
    evt->data.admin_stats.uptime_seconds = p->data.admin_stats.uptime_seconds;
    evt->data.admin_stats.resident_memory_bytes = p->data.admin_stats.resident_memory_bytes;
    evt->data.admin_stats.sqlite_wal_bytes = p->data.admin_stats.sqlite_wal_bytes;
    evt->data.admin_stats.last_backup_unix = p->data.admin_stats.last_backup_unix;
    evt->data.admin_stats.tls_cert_expiry_unix = p->data.admin_stats.tls_cert_expiry_unix;
    uint8_t n = p->data.admin_stats.fed_peer_count;
    if (n > PROTO_MAX_FED_PEERS) {
        n = PROTO_MAX_FED_PEERS;
    }
    evt->data.admin_stats.fed_peer_count = n;
    for (uint8_t i = 0; i < n; i++) {
        evt->data.admin_stats.fed_peers[i].is_up = p->data.admin_stats.fed_peers[i].is_up;
        v19_copy(evt->data.admin_stats.fed_peers[i].label, sizeof(evt->data.admin_stats.fed_peers[i].label),
                 p->data.admin_stats.fed_peers[i].label);
    }
}

static void net_v19_on_user(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_ADMIN_USER;
    evt->data.admin_user.user_id = p->data.admin_user.user_id;
    evt->data.admin_user.role = p->data.admin_user.role;
    evt->data.admin_user.flags = p->data.admin_user.flags;
    evt->data.admin_user.session_count = p->data.admin_user.session_count;
    evt->data.admin_user.stored_bytes = p->data.admin_user.stored_bytes;
    evt->data.admin_user.quota_bytes = p->data.admin_user.quota_bytes;
    evt->data.admin_user.created_at_ms = p->data.admin_user.created_at_ms;
    v19_copy(evt->data.admin_user.name, sizeof(evt->data.admin_user.name), p->data.admin_user.name);
}

static void net_v19_on_audit(const Packet *p, NetEvent *evt) {
    evt->type = NET_EVT_ADMIN_AUDIT;
    evt->data.admin_audit.entry_id = p->data.admin_audit.entry_id;
    evt->data.admin_audit.at_ms = p->data.admin_audit.at_ms;
    evt->data.admin_audit.actor_id = p->data.admin_audit.actor_id;
    evt->data.admin_audit.action = p->data.admin_audit.action;
    evt->data.admin_audit.target_kind = p->data.admin_audit.target_kind;
    evt->data.admin_audit.target_id = p->data.admin_audit.target_id;
    v19_copy(evt->data.admin_audit.detail, sizeof(evt->data.admin_audit.detail), p->data.admin_audit.detail);
    memcpy(evt->data.admin_audit.hash, p->data.admin_audit.hash, PROTO_AUDIT_HASH_BYTES);
}

ErrCode net_v19_on_packet(const Packet *p, NetEvent *evt) {
    switch (p->type) {
    case PACKET_ADMIN_RESULT:
        evt->type = NET_EVT_ADMIN_RESULT;
        evt->data.admin_result.op = p->data.admin_result.op;
        evt->data.admin_result.error =
            (p->data.admin_result.error == 0) ? ERR_OK : proto_error_to_err((ProtoError)p->data.admin_result.error);
        evt->data.admin_result.target_id = p->data.admin_result.target_id;
        evt->data.admin_result.value = p->data.admin_result.value;
        v19_copy(evt->data.admin_result.text, sizeof(evt->data.admin_result.text), p->data.admin_result.text);
        return ERR_OK;
    case PACKET_ADMIN_USER:
        net_v19_on_user(p, evt);
        return ERR_OK;
    case PACKET_ADMIN_AUDIT:
        net_v19_on_audit(p, evt);
        return ERR_OK;
    case PACKET_ADMIN_REPORT:
        return net_v19_on_report(p, evt);
    case PACKET_ADMIN_STATS:
        net_v19_on_stats(p, evt);
        return ERR_OK;
    case PACKET_ADMIN_LIST_DONE:
        evt->type = NET_EVT_ADMIN_LIST_DONE;
        evt->data.admin_list_done.op = p->data.admin_list_done.op;
        evt->data.admin_list_done.count = p->data.admin_list_done.count;
        evt->data.admin_list_done.has_more = p->data.admin_list_done.has_more;
        evt->data.admin_list_done.next_cursor = p->data.admin_list_done.next_cursor;
        return ERR_OK;
    case PACKET_MODERATION:
        evt->type = NET_EVT_MODERATION;
        evt->data.moderation.kind = p->data.moderation.kind;
        evt->data.moderation.channel_id = p->data.moderation.channel_id;
        evt->data.moderation.message_id = p->data.moderation.message_id;
        evt->data.moderation.by_user_id = p->data.moderation.by_user_id;
        v19_copy(evt->data.moderation.note, sizeof(evt->data.moderation.note), p->data.moderation.note);
        return ERR_OK;
    default:
        return ERR_MALFORMED_PACKET;
    }
}

void net_v19_event_release(NetEvent *evt) {
    if (evt->type == NET_EVT_ADMIN_REPORT) {
        if (evt->data.admin_report.sealed != NULL) {
            crypto_wipe(evt->data.admin_report.sealed, evt->data.admin_report.sealed_len);
        }
        free(evt->data.admin_report.sealed);
        evt->data.admin_report.sealed = NULL;
        evt->data.admin_report.sealed_len = 0;
    } else if (evt->type == NET_EVT_ADMIN_RESULT) {
        crypto_wipe(evt->data.admin_result.text, sizeof(evt->data.admin_result.text));
    }
}
