#include <string.h>

#include "net/protocol_internal.h"

bool proto_admin_text_is_valid(StrSlice text, size_t max_len) {
    if (text.len == 0) {
        return true;
    }
    if (text.ptr == NULL || text.len > max_len) {
        return false;
    }
    return utf8_is_valid(text.ptr, text.len) && !str_has_control_chars(text, false);
}

bool proto_role_is_known(uint32_t role) {
    return role <= (uint32_t)PROTO_ROLE_SINGLE_GUEST;
}

static bool proto_posting_is_known(uint32_t policy) {
    return policy <= (uint32_t)PROTO_POST_MANAGERS_THREADS_OPEN;
}

static bool proto_emoji_policy_is_known(uint32_t policy) {
    return policy <= (uint32_t)PROTO_EMOJI_POLICY_ADMINS;
}

static bool proto_admin_op_is_known(uint32_t op) {
    return op >= (uint32_t)PROTO_ADMIN_LIST_USERS && op <= (uint32_t)PROTO_ADMIN_OP_MAX;
}

static bool proto_report_reason_is_known(uint32_t reason) {
    return reason >= (uint32_t)PROTO_REPORT_SPAM && reason <= (uint32_t)PROTO_REPORT_OTHER;
}

static bool proto_report_status_is_known(uint32_t status) {
    return status <= (uint32_t)PROTO_REPORT_RESOLVED;
}

static bool proto_moderation_kind_is_known(uint32_t kind) {
    return kind == (uint32_t)PROTO_MODERATION_MESSAGE_REMOVED || kind == (uint32_t)PROTO_MODERATION_WARNING;
}

static bool proto_result_error_is_known(uint8_t error) {
    return error == 0 || (error >= (uint8_t)PROTO_ERR_NAME_TAKEN && error <= (uint8_t)PROTO_ERR_INFO_BARRIER);
}

static bool proto_is_token_text(StrSlice s, size_t min_len, size_t max_len) {
    if (s.len < min_len || s.len > max_len || (s.len > 0 && s.ptr == NULL)) {
        return false;
    }
    for (size_t i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        if (c <= 0x20u || c >= 0x7Fu) {
            return false;
        }
    }
    return true;
}

static bool proto_starts_with(StrSlice s, const char *prefix) {
    size_t n = strlen(prefix);
    return s.len >= n && memcmp(s.ptr, prefix, n) == 0;
}

static bool proto_sso_url_is_valid(StrSlice url) {
    if (!proto_is_token_text(url, 9, PROTO_MAX_SSO_URL_BYTES)) {
        return false;
    }
    if (proto_starts_with(url, "https://")) {
        return url.len > 8;
    }
    static const char *const loopback[] = {"http://127.0.0.1:", "http://127.0.0.1/", "http://localhost:",
                                           "http://localhost/", "http://[::1]:", "http://[::1]/"};
    for (size_t i = 0; i < sizeof(loopback) / sizeof(loopback[0]); i++) {
        if (proto_starts_with(url, loopback[i])) {
            return true;
        }
    }
    return false;
}

static bool proto_id_token_is_valid(ByteSlice token) {
    if (token.len == 0 || token.len > PROTO_MAX_ID_TOKEN_BYTES || token.ptr == NULL) {
        return false;
    }
    for (size_t i = 0; i < token.len; i++) {
        uint8_t c = token.ptr[i];
        bool is_b64url = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
                         c == '_';
        if (!is_b64url && c != '.') {
            return false;
        }
    }
    return true;
}

static bool proto_ids_strictly_ascending(const uint64_t *ids, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (ids[i] == 0 || (i > 0 && ids[i] <= ids[i - 1u])) {
            return false;
        }
    }
    return true;
}

static bool reader_u16_bytes(Reader *r, size_t max_len, ByteSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len > max_len || !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = bytes_make(bytes, len);
    return true;
}

static void writer_u16_bytes(Writer *w, ByteSlice bytes) {
    writer_u16(w, (uint16_t)bytes.len);
    if (bytes.len > 0) {
        writer_bytes(w, bytes.ptr, bytes.len);
    }
}

static bool reader_line(Reader *r, size_t max_len, StrSlice *out) {
    return reader_short_text(r, max_len, out) && proto_admin_text_is_valid(*out, max_len);
}

ErrCode proto_policy_signed_bytes(const uint8_t identity[PROTO_IDENTITY_BYTES], StrSlice workspace_name,
                                  uint8_t compliance_flags, int64_t issued_at_ms, uint8_t *out, size_t cap,
                                  size_t *out_len) {
    if (identity == NULL || out == NULL || out_len == NULL || workspace_name.len > PROTO_MAX_WORKSPACE_NAME_BYTES ||
        issued_at_ms < 0 || (workspace_name.len > 0 && workspace_name.ptr == NULL)) {
        return ERR_INVALID_ARG;
    }
    size_t need = PROTO_POLICY_DOMAIN_BYTES + PROTO_IDENTITY_BYTES + 1u + workspace_name.len + 1u + 8u;
    if (cap < need) {
        return ERR_BUFFER_TOO_SMALL;
    }
    size_t pos = 0;
    memcpy(out + pos, PROTO_POLICY_DOMAIN, PROTO_POLICY_DOMAIN_BYTES);
    pos += PROTO_POLICY_DOMAIN_BYTES;
    memcpy(out + pos, identity, PROTO_IDENTITY_BYTES);
    pos += PROTO_IDENTITY_BYTES;
    out[pos++] = (uint8_t)workspace_name.len;
    if (workspace_name.len > 0) {
        memcpy(out + pos, workspace_name.ptr, workspace_name.len);
        pos += workspace_name.len;
    }
    out[pos++] = compliance_flags;
    uint64_t at = (uint64_t)issued_at_ms;
    for (size_t i = 0; i < 8u; i++) {
        out[pos + i] = (uint8_t)(at >> (56u - 8u * i));
    }
    pos += 8u;
    *out_len = pos;
    return ERR_OK;
}

bool proto_v19_channel_tail_is_valid(const Packet *p) {
    return proto_posting_is_known((uint32_t)p->data.channel.posting_policy) &&
           p->data.channel.manager_count <= PROTO_MAX_CHANNEL_MANAGERS &&
           proto_ids_strictly_ascending(p->data.channel.manager_ids, p->data.channel.manager_count);
}

void proto_v19_write_channel_tail(Writer *w, const Packet *p) {
    writer_u8(w, (uint8_t)p->data.channel.posting_policy);
    writer_u8(w, p->data.channel.manager_count);
    for (uint8_t i = 0; i < p->data.channel.manager_count; i++) {
        writer_u64(w, p->data.channel.manager_ids[i]);
    }
}

bool proto_v19_read_channel_tail(Reader *r, Packet *p) {
    uint8_t policy = 0;
    if (!reader_u8(r, &policy) || !proto_posting_is_known(policy) ||
        !reader_u8(r, &p->data.channel.manager_count) ||
        p->data.channel.manager_count > PROTO_MAX_CHANNEL_MANAGERS) {
        return false;
    }
    p->data.channel.posting_policy = (ProtoPostingPolicy)policy;
    for (uint8_t i = 0; i < p->data.channel.manager_count; i++) {
        if (!reader_u64(r, &p->data.channel.manager_ids[i])) {
            return false;
        }
    }
    return proto_ids_strictly_ascending(p->data.channel.manager_ids, p->data.channel.manager_count);
}

bool proto_v19_workspace_tail_is_valid(const Packet *p) {
    if ((p->data.workspace_info.compliance_flags & (uint8_t)~PROTO_COMPLIANCE_MASK) != 0 ||
        !proto_emoji_policy_is_known((uint32_t)p->data.workspace_info.emoji_policy) ||
        p->data.workspace_info.policy_issued_at_ms < 0) {
        return false;
    }
    if (!p->data.workspace_info.has_sso) {
        return true;
    }
    return proto_sso_url_is_valid(p->data.workspace_info.sso_authorize_url) &&
           proto_sso_url_is_valid(p->data.workspace_info.sso_token_url) &&
           proto_is_token_text(p->data.workspace_info.sso_client_id, 1, PROTO_MAX_SSO_CLIENT_ID_BYTES);
}

void proto_v19_write_workspace_tail(Writer *w, const Packet *p) {
    writer_u8(w, p->data.workspace_info.compliance_flags);
    writer_u8(w, (uint8_t)p->data.workspace_info.emoji_policy);
    writer_u64(w, (uint64_t)p->data.workspace_info.policy_issued_at_ms);
    writer_bytes(w, p->data.workspace_info.policy_signature, PROTO_SIGNATURE_BYTES);
    writer_u8(w, p->data.workspace_info.has_sso ? 1u : 0u);
    if (p->data.workspace_info.has_sso) {
        writer_short_text(w, p->data.workspace_info.sso_authorize_url);
        writer_short_text(w, p->data.workspace_info.sso_token_url);
        writer_short_text(w, p->data.workspace_info.sso_client_id);
    }
}

bool proto_v19_read_workspace_tail(Reader *r, Packet *p) {
    uint8_t emoji_policy = 0;
    if (!reader_u8(r, &p->data.workspace_info.compliance_flags) || !reader_u8(r, &emoji_policy) ||
        !proto_emoji_policy_is_known(emoji_policy) ||
        !reader_time_ms(r, &p->data.workspace_info.policy_issued_at_ms) ||
        !reader_fixed_bytes(r, p->data.workspace_info.policy_signature, PROTO_SIGNATURE_BYTES) ||
        !reader_bool(r, &p->data.workspace_info.has_sso)) {
        return false;
    }
    p->data.workspace_info.emoji_policy = (ProtoEmojiPolicy)emoji_policy;
    if (p->data.workspace_info.has_sso &&
        (!reader_short_text(r, PROTO_MAX_SSO_URL_BYTES, &p->data.workspace_info.sso_authorize_url) ||
         !reader_short_text(r, PROTO_MAX_SSO_URL_BYTES, &p->data.workspace_info.sso_token_url) ||
         !reader_short_text(r, PROTO_MAX_SSO_CLIENT_ID_BYTES, &p->data.workspace_info.sso_client_id))) {
        return false;
    }
    return proto_v19_workspace_tail_is_valid(p);
}

bool proto_v19_sso_auth_is_valid(const Packet *p) {
    return p->data.auth.purpose == PROTO_AUTH_CHAT &&
           proto_is_token_text(p->data.auth.sso_nonce, 1, PROTO_MAX_SSO_NONCE_BYTES) &&
           proto_id_token_is_valid(p->data.auth.id_token);
}

void proto_v19_write_sso_auth(Writer *w, const Packet *p) {
    writer_short_text(w, p->data.auth.sso_nonce);
    writer_u16_bytes(w, p->data.auth.id_token);
}

bool proto_v19_read_sso_auth(Reader *r, Packet *p) {
    return reader_short_text(r, PROTO_MAX_SSO_NONCE_BYTES, &p->data.auth.sso_nonce) &&
           reader_u16_bytes(r, PROTO_MAX_ID_TOKEN_BYTES, &p->data.auth.id_token) && proto_v19_sso_auth_is_valid(p);
}

bool proto_v19_owns(PacketType type) {
    switch (type) {
    case PACKET_ADMIN:
    case PACKET_REPORT_MESSAGE:
    case PACKET_ADMIN_RESULT:
    case PACKET_ADMIN_USER:
    case PACKET_ADMIN_AUDIT:
    case PACKET_ADMIN_REPORT:
    case PACKET_ADMIN_STATS:
    case PACKET_ADMIN_LIST_DONE:
    case PACKET_MODERATION:
        return true;
    default:
        return false;
    }
}

static bool proto_v19_report_is_encodable(const Packet *p) {
    return p->data.admin_report.report_id != 0 && p->data.admin_report.channel_id != 0 &&
           p->data.admin_report.message_id != 0 && p->data.admin_report.reporter_id != 0 &&
           proto_report_reason_is_known((uint32_t)p->data.admin_report.reason) &&
           proto_report_status_is_known((uint32_t)p->data.admin_report.status) &&
           p->data.admin_report.created_at_ms >= 0 &&
           proto_admin_text_is_valid(p->data.admin_report.note, PROTO_MAX_REPORT_NOTE_BYTES) &&
           p->data.admin_report.sealed.len <= PROTO_MAX_REPORT_SEALED_BYTES;
}

static bool proto_v19_stats_is_encodable(const Packet *p) {
    if (!proto_emoji_policy_is_known((uint32_t)p->data.admin_stats.emoji_policy) ||
        p->data.admin_stats.last_gc_at_ms < 0) {
        return false;
    }
    if (!p->data.admin_stats.has_health) {
        return true;
    }
    if ((p->data.admin_stats.health_flags & (uint8_t)~PROTO_HEALTH_FLAGS_MASK) != 0 ||
        p->data.admin_stats.fed_peer_count > PROTO_MAX_FED_PEERS) {
        return false;
    }
    for (uint8_t i = 0; i < p->data.admin_stats.fed_peer_count; i++) {
        StrSlice label = p->data.admin_stats.fed_peers[i].label;
        if (label.len == 0 || !proto_admin_text_is_valid(label, PROTO_MAX_PEER_LABEL_BYTES)) {
            return false;
        }
    }
    return true;
}

bool proto_v19_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_ADMIN:
        return proto_admin_op_is_known((uint32_t)p->data.admin.op) &&
               proto_admin_text_is_valid(p->data.admin.text, PROTO_MAX_ADMIN_TEXT_BYTES);
    case PACKET_REPORT_MESSAGE:
        return p->data.report_message.channel_id != 0 && p->data.report_message.message_id != 0 &&
               proto_report_reason_is_known((uint32_t)p->data.report_message.reason) &&
               proto_admin_text_is_valid(p->data.report_message.note, PROTO_MAX_REPORT_NOTE_BYTES) &&
               p->data.report_message.sealed.len <= PROTO_MAX_REPORT_SEALED_BYTES;
    case PACKET_ADMIN_RESULT:
        return proto_result_error_is_known(p->data.admin_result.error) &&
               proto_admin_text_is_valid(p->data.admin_result.text, PROTO_MAX_ADMIN_TEXT_BYTES);
    case PACKET_ADMIN_USER:
        return p->data.admin_user.user_id != 0 && proto_role_is_known((uint32_t)p->data.admin_user.role) &&
               (p->data.admin_user.flags & (uint8_t)~PROTO_ADMIN_USER_FLAGS_MASK) == 0 &&
               p->data.admin_user.created_at_ms >= 0 &&
               proto_user_packet_name_is_valid((p->data.admin_user.flags & PROTO_ADMIN_USER_REMOTE) != 0,
                                               p->data.admin_user.name);
    case PACKET_ADMIN_AUDIT:
        return p->data.admin_audit.entry_id != 0 && p->data.admin_audit.at_ms >= 0 &&
               proto_admin_text_is_valid(p->data.admin_audit.detail, PROTO_MAX_AUDIT_DETAIL_BYTES);
    case PACKET_ADMIN_REPORT:
        return proto_v19_report_is_encodable(p);
    case PACKET_ADMIN_STATS:
        return proto_v19_stats_is_encodable(p);
    case PACKET_ADMIN_LIST_DONE:
        return proto_admin_op_is_known(p->data.admin_list_done.op);
    case PACKET_MODERATION:
        return proto_moderation_kind_is_known((uint32_t)p->data.moderation.kind) &&
               p->data.moderation.channel_id != 0 &&
               proto_admin_text_is_valid(p->data.moderation.note, PROTO_MAX_REPORT_NOTE_BYTES);
    default:
        return false;
    }
}

static void proto_v19_write_report(Writer *w, const Packet *p) {
    writer_u64(w, p->data.admin_report.report_id);
    writer_u64(w, p->data.admin_report.channel_id);
    writer_u64(w, p->data.admin_report.message_id);
    writer_u64(w, p->data.admin_report.reporter_id);
    writer_u64(w, p->data.admin_report.author_id);
    writer_u8(w, (uint8_t)p->data.admin_report.reason);
    writer_u8(w, (uint8_t)p->data.admin_report.status);
    writer_u64(w, (uint64_t)p->data.admin_report.created_at_ms);
    writer_short_text(w, p->data.admin_report.note);
    writer_u16_bytes(w, p->data.admin_report.sealed);
}

static void proto_v19_write_stats(Writer *w, const Packet *p) {
    writer_u64(w, p->data.admin_stats.db_bytes);
    writer_u64(w, p->data.admin_stats.segment_bytes);
    writer_u64(w, p->data.admin_stats.segment_records);
    writer_u64(w, p->data.admin_stats.blob_bytes);
    writer_u32(w, p->data.admin_stats.blob_files);
    writer_u32(w, p->data.admin_stats.user_count);
    writer_u32(w, p->data.admin_stats.channel_count);
    writer_u64(w, p->data.admin_stats.default_quota_bytes);
    writer_u32(w, p->data.admin_stats.retention_days);
    writer_u32(w, p->data.admin_stats.retention_rules);
    writer_u8(w, (uint8_t)p->data.admin_stats.emoji_policy);
    writer_u32(w, p->data.admin_stats.open_reports);
    writer_u64(w, (uint64_t)p->data.admin_stats.last_gc_at_ms);
    writer_u64(w, p->data.admin_stats.last_gc_bytes);
    if (!p->data.admin_stats.has_health) {
        return;
    }
    writer_u8(w, p->data.admin_stats.health_flags);
    writer_u32(w, p->data.admin_stats.users_online);
    writer_u32(w, p->data.admin_stats.connections_active);
    writer_u32(w, p->data.admin_stats.huddles_active);
    writer_u64(w, p->data.admin_stats.uptime_seconds);
    writer_u64(w, p->data.admin_stats.resident_memory_bytes);
    writer_u64(w, p->data.admin_stats.sqlite_wal_bytes);
    writer_u64(w, p->data.admin_stats.last_backup_unix);
    writer_u64(w, p->data.admin_stats.tls_cert_expiry_unix);
    writer_u8(w, p->data.admin_stats.fed_peer_count);
    for (uint8_t i = 0; i < p->data.admin_stats.fed_peer_count; i++) {
        writer_u8(w, p->data.admin_stats.fed_peers[i].is_up ? 1u : 0u);
        writer_short_text(w, p->data.admin_stats.fed_peers[i].label);
    }
}

static void proto_v19_write_admin_user(Writer *w, const Packet *p) {
    writer_u64(w, p->data.admin_user.user_id);
    writer_u8(w, (uint8_t)p->data.admin_user.role);
    writer_u8(w, p->data.admin_user.flags);
    writer_u32(w, p->data.admin_user.session_count);
    writer_u64(w, p->data.admin_user.stored_bytes);
    writer_u64(w, p->data.admin_user.quota_bytes);
    writer_u64(w, (uint64_t)p->data.admin_user.created_at_ms);
    writer_name(w, p->data.admin_user.name);
}

static void proto_v19_write_audit(Writer *w, const Packet *p) {
    writer_u64(w, p->data.admin_audit.entry_id);
    writer_u64(w, (uint64_t)p->data.admin_audit.at_ms);
    writer_u64(w, p->data.admin_audit.actor_id);
    writer_u16(w, p->data.admin_audit.action);
    writer_u8(w, p->data.admin_audit.target_kind);
    writer_u64(w, p->data.admin_audit.target_id);
    writer_short_text(w, p->data.admin_audit.detail);
    writer_bytes(w, p->data.admin_audit.hash, PROTO_AUDIT_HASH_BYTES);
}

void proto_v19_write_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_ADMIN:
        writer_u8(w, (uint8_t)p->data.admin.op);
        writer_u64(w, p->data.admin.target_id);
        writer_u64(w, p->data.admin.target2_id);
        writer_u32(w, p->data.admin.value);
        writer_short_text(w, p->data.admin.text);
        break;
    case PACKET_REPORT_MESSAGE:
        writer_u64(w, p->data.report_message.channel_id);
        writer_u64(w, p->data.report_message.message_id);
        writer_u8(w, (uint8_t)p->data.report_message.reason);
        writer_short_text(w, p->data.report_message.note);
        writer_u16_bytes(w, p->data.report_message.sealed);
        break;
    case PACKET_ADMIN_RESULT:
        writer_u8(w, p->data.admin_result.op);
        writer_u8(w, p->data.admin_result.error);
        writer_u64(w, p->data.admin_result.target_id);
        writer_u64(w, p->data.admin_result.value);
        writer_short_text(w, p->data.admin_result.text);
        break;
    case PACKET_ADMIN_USER:      proto_v19_write_admin_user(w, p); break;
    case PACKET_ADMIN_AUDIT:     proto_v19_write_audit(w, p); break;
    case PACKET_ADMIN_REPORT:    proto_v19_write_report(w, p); break;
    case PACKET_ADMIN_STATS:     proto_v19_write_stats(w, p); break;
    case PACKET_ADMIN_LIST_DONE:
        writer_u8(w, p->data.admin_list_done.op);
        writer_u32(w, p->data.admin_list_done.count);
        writer_u8(w, p->data.admin_list_done.has_more ? 1u : 0u);
        writer_u64(w, p->data.admin_list_done.next_cursor);
        break;
    case PACKET_MODERATION:
        writer_u8(w, (uint8_t)p->data.moderation.kind);
        writer_u64(w, p->data.moderation.channel_id);
        writer_u64(w, p->data.moderation.message_id);
        writer_u64(w, p->data.moderation.by_user_id);
        writer_short_text(w, p->data.moderation.note);
        break;
    default:
        break;
    }
}

bool proto_v19_decode_to_server(Reader *r, Packet *p) {
    uint8_t byte = 0;
    switch (p->type) {
    case PACKET_ADMIN:
        if (!reader_u8(r, &byte) || !proto_admin_op_is_known(byte)) {
            return false;
        }
        p->data.admin.op = (ProtoAdminOp)byte;
        return reader_u64(r, &p->data.admin.target_id) && reader_u64(r, &p->data.admin.target2_id) &&
               reader_u32(r, &p->data.admin.value) && reader_line(r, PROTO_MAX_ADMIN_TEXT_BYTES, &p->data.admin.text);
    case PACKET_REPORT_MESSAGE:
        if (!reader_id(r, &p->data.report_message.channel_id) || !reader_id(r, &p->data.report_message.message_id) ||
            !reader_u8(r, &byte) || !proto_report_reason_is_known(byte)) {
            return false;
        }
        p->data.report_message.reason = (ProtoReportReason)byte;
        return reader_line(r, PROTO_MAX_REPORT_NOTE_BYTES, &p->data.report_message.note) &&
               reader_u16_bytes(r, PROTO_MAX_REPORT_SEALED_BYTES, &p->data.report_message.sealed);
    default:
        return false;
    }
}

static bool reader_admin_user(Reader *r, Packet *p) {
    uint8_t role = 0;
    if (!reader_id(r, &p->data.admin_user.user_id) || !reader_u8(r, &role) || !proto_role_is_known(role) ||
        !reader_u8(r, &p->data.admin_user.flags) ||
        (p->data.admin_user.flags & (uint8_t)~PROTO_ADMIN_USER_FLAGS_MASK) != 0 ||
        !reader_u32(r, &p->data.admin_user.session_count) || !reader_u64(r, &p->data.admin_user.stored_bytes) ||
        !reader_u64(r, &p->data.admin_user.quota_bytes) || !reader_time_ms(r, &p->data.admin_user.created_at_ms) ||
        !reader_name(r, &p->data.admin_user.name)) {
        return false;
    }
    p->data.admin_user.role = (ProtoRole)role;
    return proto_user_packet_name_is_valid((p->data.admin_user.flags & PROTO_ADMIN_USER_REMOTE) != 0,
                                           p->data.admin_user.name);
}

static bool reader_admin_audit(Reader *r, Packet *p) {
    return reader_id(r, &p->data.admin_audit.entry_id) && reader_time_ms(r, &p->data.admin_audit.at_ms) &&
           reader_u64(r, &p->data.admin_audit.actor_id) && reader_u16(r, &p->data.admin_audit.action) &&
           reader_u8(r, &p->data.admin_audit.target_kind) && reader_u64(r, &p->data.admin_audit.target_id) &&
           reader_line(r, PROTO_MAX_AUDIT_DETAIL_BYTES, &p->data.admin_audit.detail) &&
           reader_fixed_bytes(r, p->data.admin_audit.hash, PROTO_AUDIT_HASH_BYTES);
}

static bool reader_admin_report(Reader *r, Packet *p) {
    uint8_t reason = 0;
    uint8_t status = 0;
    if (!reader_id(r, &p->data.admin_report.report_id) || !reader_id(r, &p->data.admin_report.channel_id) ||
        !reader_id(r, &p->data.admin_report.message_id) || !reader_id(r, &p->data.admin_report.reporter_id) ||
        !reader_u64(r, &p->data.admin_report.author_id) || !reader_u8(r, &reason) ||
        !proto_report_reason_is_known(reason) || !reader_u8(r, &status) || !proto_report_status_is_known(status) ||
        !reader_time_ms(r, &p->data.admin_report.created_at_ms)) {
        return false;
    }
    p->data.admin_report.reason = (ProtoReportReason)reason;
    p->data.admin_report.status = (ProtoReportStatus)status;
    return reader_line(r, PROTO_MAX_REPORT_NOTE_BYTES, &p->data.admin_report.note) &&
           reader_u16_bytes(r, PROTO_MAX_REPORT_SEALED_BYTES, &p->data.admin_report.sealed);
}

static bool reader_admin_stats_health(Reader *r, Packet *p) {
    if (!reader_u8(r, &p->data.admin_stats.health_flags) ||
        (p->data.admin_stats.health_flags & (uint8_t)~PROTO_HEALTH_FLAGS_MASK) != 0 ||
        !reader_u32(r, &p->data.admin_stats.users_online) ||
        !reader_u32(r, &p->data.admin_stats.connections_active) ||
        !reader_u32(r, &p->data.admin_stats.huddles_active) ||
        !reader_u64(r, &p->data.admin_stats.uptime_seconds) ||
        !reader_u64(r, &p->data.admin_stats.resident_memory_bytes) ||
        !reader_u64(r, &p->data.admin_stats.sqlite_wal_bytes) ||
        !reader_u64(r, &p->data.admin_stats.last_backup_unix) ||
        !reader_u64(r, &p->data.admin_stats.tls_cert_expiry_unix) ||
        !reader_u8(r, &p->data.admin_stats.fed_peer_count) ||
        p->data.admin_stats.fed_peer_count > PROTO_MAX_FED_PEERS) {
        return false;
    }
    for (uint8_t i = 0; i < p->data.admin_stats.fed_peer_count; i++) {
        if (!reader_bool(r, &p->data.admin_stats.fed_peers[i].is_up) ||
            !reader_line(r, PROTO_MAX_PEER_LABEL_BYTES, &p->data.admin_stats.fed_peers[i].label) ||
            p->data.admin_stats.fed_peers[i].label.len == 0) {
            return false;
        }
    }
    p->data.admin_stats.has_health = true;
    return true;
}

static bool reader_admin_stats(Reader *r, Packet *p) {
    uint8_t emoji_policy = 0;
    if (!reader_u64(r, &p->data.admin_stats.db_bytes) || !reader_u64(r, &p->data.admin_stats.segment_bytes) ||
        !reader_u64(r, &p->data.admin_stats.segment_records) || !reader_u64(r, &p->data.admin_stats.blob_bytes) ||
        !reader_u32(r, &p->data.admin_stats.blob_files) || !reader_u32(r, &p->data.admin_stats.user_count) ||
        !reader_u32(r, &p->data.admin_stats.channel_count) ||
        !reader_u64(r, &p->data.admin_stats.default_quota_bytes) ||
        !reader_u32(r, &p->data.admin_stats.retention_days) || !reader_u32(r, &p->data.admin_stats.retention_rules) ||
        !reader_u8(r, &emoji_policy) || !proto_emoji_policy_is_known(emoji_policy)) {
        return false;
    }
    p->data.admin_stats.emoji_policy = (ProtoEmojiPolicy)emoji_policy;
    if (!reader_u32(r, &p->data.admin_stats.open_reports) || !reader_time_ms(r, &p->data.admin_stats.last_gc_at_ms) ||
        !reader_u64(r, &p->data.admin_stats.last_gc_bytes)) {
        return false;
    }
    if (r->pos == r->data.len) {
        p->data.admin_stats.has_health = false;
        return true;
    }
    return reader_admin_stats_health(r, p);
}

static bool reader_moderation(Reader *r, Packet *p) {
    uint8_t kind = 0;
    if (!reader_u8(r, &kind) || !proto_moderation_kind_is_known(kind)) {
        return false;
    }
    p->data.moderation.kind = (ProtoModerationKind)kind;
    return reader_id(r, &p->data.moderation.channel_id) && reader_u64(r, &p->data.moderation.message_id) &&
           reader_u64(r, &p->data.moderation.by_user_id) &&
           reader_line(r, PROTO_MAX_REPORT_NOTE_BYTES, &p->data.moderation.note);
}

bool proto_v19_decode_to_client(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_ADMIN_RESULT:
        return reader_u8(r, &p->data.admin_result.op) && reader_u8(r, &p->data.admin_result.error) &&
               proto_result_error_is_known(p->data.admin_result.error) &&
               reader_u64(r, &p->data.admin_result.target_id) && reader_u64(r, &p->data.admin_result.value) &&
               reader_line(r, PROTO_MAX_ADMIN_TEXT_BYTES, &p->data.admin_result.text);
    case PACKET_ADMIN_USER:   return reader_admin_user(r, p);
    case PACKET_ADMIN_AUDIT:  return reader_admin_audit(r, p);
    case PACKET_ADMIN_REPORT: return reader_admin_report(r, p);
    case PACKET_ADMIN_STATS:  return reader_admin_stats(r, p);
    case PACKET_ADMIN_LIST_DONE:
        return reader_u8(r, &p->data.admin_list_done.op) && proto_admin_op_is_known(p->data.admin_list_done.op) &&
               reader_u32(r, &p->data.admin_list_done.count) && reader_bool(r, &p->data.admin_list_done.has_more) &&
               reader_u64(r, &p->data.admin_list_done.next_cursor);
    case PACKET_MODERATION:   return reader_moderation(r, p);
    default:
        return false;
    }
}

void proto_v19_frame_header(const Packet *p, ProtoFrameHeader *hdr) {
    switch (p->type) {
    case PACKET_REPORT_MESSAGE:
        hdr->channel_id = p->data.report_message.channel_id;
        hdr->message_id = p->data.report_message.message_id;
        break;
    case PACKET_ADMIN_REPORT:
        hdr->channel_id = p->data.admin_report.channel_id;
        hdr->message_id = p->data.admin_report.message_id;
        break;
    case PACKET_MODERATION:
        hdr->channel_id = p->data.moderation.channel_id;
        hdr->message_id = p->data.moderation.message_id;
        break;
    default:
        break;
    }
}
