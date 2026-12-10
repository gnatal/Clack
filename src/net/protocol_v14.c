// Wire protocol v14 (Part 15): presence, rich profiles, user groups and the
// account security packets (password change, deletion, TOTP, key backup,
// device linking). See documentation/protocol_v14.md.
//
// Same rules as protocol.c: decoders reject truncated bodies, trailing
// bytes, zero ids where an id is required, booleans other than 0/1 and
// unknown enum values; encoders refuse anything their own decoder would.

#include <string.h>

#include "core/profile.h"
#include "net/protocol_internal.h"

// ===========================================================================
// Shared pieces: profile extras and field labels
// ===========================================================================

void proto_write_profile_extras(Writer *w, const ProfileExtras *extras) {
    writer_short_text(w, extras->status_emoji);
    writer_u64(w, (uint64_t)extras->status_expires_at_ms);
    writer_short_text(w, extras->pronouns);
    writer_short_text(w, extras->title);
    writer_short_text(w, extras->timezone);
    writer_u16(w, (uint16_t)extras->utc_offset_min);  // Two's complement on the wire.
    writer_u8(w, extras->field_count);
    for (uint8_t i = 0; i < extras->field_count; i++) {
        writer_u8(w, extras->fields[i].index);
        writer_short_text(w, extras->fields[i].value);
    }
}

// The wire carries the offset as a two's complement u16; convert without
// relying on implementation-defined narrowing.
static int32_t proto_offset_from_wire(uint16_t raw) {
    return (raw >= 0x8000u) ? (int32_t)raw - 0x10000 : (int32_t)raw;
}

static bool proto_read_custom_fields(Reader *r, ProfileExtras *e) {
    if (!reader_u8(r, &e->field_count) || e->field_count > PROFILE_MAX_CUSTOM_FIELDS) {
        return false;
    }
    for (uint8_t i = 0; i < e->field_count; i++) {
        if (!reader_u8(r, &e->fields[i].index) ||
            !reader_short_text(r, PROFILE_MAX_FIELD_VALUE_BYTES, &e->fields[i].value)) {
            return false;
        }
    }
    return true;
}

bool proto_read_profile_extras(Reader *r, ProfileExtras *out) {
    ProfileExtras e = {0};
    uint16_t offset_raw = 0;
    if (!reader_short_text(r, PROFILE_MAX_STATUS_EMOJI_BYTES, &e.status_emoji) ||
        !reader_time_ms(r, &e.status_expires_at_ms) ||
        !reader_short_text(r, PROFILE_MAX_PRONOUNS_BYTES, &e.pronouns) ||
        !reader_short_text(r, PROFILE_MAX_TITLE_BYTES, &e.title) ||
        !reader_short_text(r, PROFILE_MAX_TIMEZONE_BYTES, &e.timezone) || !reader_u16(r, &offset_raw)) {
        return false;
    }
    int32_t offset = proto_offset_from_wire(offset_raw);
    if (!profile_utc_offset_is_valid(offset) || !proto_read_custom_fields(r, &e)) {
        return false;
    }
    e.utc_offset_min = (int16_t)offset;
    if (!profile_extras_is_valid(&e)) {
        return false;
    }
    *out = e;
    return true;
}

ErrCode proto_profile_extras_encode(const ProfileExtras *extras, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (extras == NULL || out == NULL || out_len == NULL || !profile_extras_is_valid(extras)) {
        return ERR_INVALID_ARG;
    }
    Writer w = {.out = out, .cap = out_cap, .pos = 0, .has_overflowed = false};
    proto_write_profile_extras(&w, extras);
    if (w.has_overflowed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.pos;
    return ERR_OK;
}

ErrCode proto_profile_extras_decode(ByteSlice in, ProfileExtras *out) {
    if (out == NULL || (in.len > 0 && in.ptr == NULL)) {
        return ERR_INVALID_ARG;
    }
    Reader r = {.data = in, .pos = 0};
    ProfileExtras extras = {0};
    if (!proto_read_profile_extras(&r, &extras) || r.pos != in.len) {
        return ERR_MALFORMED_PACKET;
    }
    *out = extras;
    return ERR_OK;
}

bool proto_profile_field_labels_are_valid(uint8_t count, const StrSlice *labels) {
    if (count > PROFILE_MAX_CUSTOM_FIELDS) {
        return false;
    }
    for (uint8_t i = 0; i < count; i++) {
        if (!profile_field_label_is_valid(labels[i])) {
            return false;
        }
    }
    return true;
}

void proto_write_profile_field_labels(Writer *w, uint8_t count, const StrSlice *labels) {
    writer_u8(w, count);
    for (uint8_t i = 0; i < count; i++) {
        writer_short_text(w, labels[i]);
    }
}

bool proto_read_profile_field_labels(Reader *r, uint8_t *out_count, StrSlice *out_labels) {
    uint8_t count = 0;
    if (!reader_u8(r, &count) || count > PROFILE_MAX_CUSTOM_FIELDS) {
        return false;
    }
    for (uint8_t i = 0; i < count; i++) {
        if (!reader_short_text(r, PROFILE_MAX_FIELD_LABEL_BYTES, &out_labels[i]) ||
            !profile_field_label_is_valid(out_labels[i])) {
            return false;
        }
    }
    *out_count = count;
    return true;
}

// ===========================================================================
// Validation
// ===========================================================================

bool proto_v14_owns(PacketType type) {
    switch (type) {
    case PACKET_SET_PRESENCE:
    case PACKET_USER_GROUP_SET:
    case PACKET_USER_GROUP:
    case PACKET_CHANGE_PASSWORD:
    case PACKET_DELETE_ACCOUNT:
    case PACKET_TOTP:
    case PACKET_TOTP_VERIFY:
    case PACKET_KEY_BACKUP:
    case PACKET_DEVICE_LINK:
        return true;
    default:
        return false;
    }
}

bool proto_v14_is_bidirectional(uint8_t type) {
    return type >= (uint8_t)PACKET_CHANGE_PASSWORD && type <= (uint8_t)PACKET_DEVICE_LINK;
}

static bool proto_presence_is_settable(uint32_t presence) {
    return presence == (uint32_t)PROTO_PRESENCE_ONLINE || presence == (uint32_t)PROTO_PRESENCE_AWAY ||
           presence == (uint32_t)PROTO_PRESENCE_DND;
}

// Strictly increasing non-zero ids: no duplicates and one canonical order.
static bool proto_ids_are_valid(ByteSlice ids, bool allow_empty) {
    if (ids.len % 8u != 0) {
        return false;
    }
    size_t count = ids.len / 8u;
    if (count > PROTO_MAX_GROUP_MEMBERS || (count == 0 && !allow_empty) || (count > 0 && ids.ptr == NULL)) {
        return false;
    }
    uint64_t previous = 0;
    for (size_t i = 0; i < count; i++) {
        uint64_t id = proto_ids_at(ids, i);
        if (id <= previous) {
            return false;
        }
        previous = id;
    }
    return true;
}

static bool proto_link_data_is_valid(ProtoDeviceLinkStep step, ByteSlice data) {
    if (data.len > 0 && data.ptr == NULL) {
        return false;
    }
    switch (step) {
    case PROTO_LINK_REQUEST:
    case PROTO_LINK_OFFER:
    case PROTO_LINK_REVEAL:
        return data.len == PROTO_DEVICE_LINK_KEY_BYTES;
    case PROTO_LINK_PAYLOAD:
        return data.len >= 1 && data.len <= PROTO_MAX_DEVICE_LINK_BYTES;
    case PROTO_LINK_CANCEL:
        return data.len == 0;
    }
    return false;
}

static bool proto_link_step_is_known(uint8_t raw) {
    return raw >= (uint8_t)PROTO_LINK_REQUEST && raw <= (uint8_t)PROTO_LINK_CANCEL;
}

static bool proto_backup_blob_is_valid(ByteSlice blob) {
    return blob.ptr != NULL && blob.len >= 1 && blob.len <= PROTO_MAX_KEY_BACKUP_BYTES;
}

static bool proto_group_set_is_encodable(const Packet *p) {
    if (p->data.user_group_set.is_delete) {
        return p->data.user_group_set.group_id != 0 && p->data.user_group_set.name.len == 0 &&
               p->data.user_group_set.member_ids.len == 0;
    }
    return proto_group_name_is_valid(p->data.user_group_set.name) &&
           proto_ids_are_valid(p->data.user_group_set.member_ids, false);
}

static bool proto_group_is_encodable(const Packet *p) {
    if (p->data.user_group.group_id == 0 || p->data.user_group.creator_id == 0 ||
        !proto_group_name_is_valid(p->data.user_group.name)) {
        return false;
    }
    return p->data.user_group.is_deleted ? p->data.user_group.member_ids.len == 0
                                         : proto_ids_are_valid(p->data.user_group.member_ids, false);
}

static bool proto_totp_is_encodable(const Packet *p) {
    if (p->data.totp.is_from_server) {
        switch (p->data.totp.state) {
        case PROTO_TOTP_STATE_PENDING:
        case PROTO_TOTP_STATE_DISABLED:
            return true;
        case PROTO_TOTP_STATE_ENABLED:
            if (p->data.totp.recovery_count > PROTO_TOTP_RECOVERY_CODES) {
                return false;
            }
            for (uint8_t i = 0; i < p->data.totp.recovery_count; i++) {
                if (!reset_code_is_valid(str_make(p->data.totp.recovery_codes[i], RESET_CODE_CHARS))) {
                    return false;
                }
            }
            return true;
        }
        return false;
    }
    switch (p->data.totp.action) {
    case PROTO_TOTP_BEGIN:   return password_is_valid(p->data.totp.password);
    case PROTO_TOTP_CONFIRM: return p->data.totp.code <= PROTO_TOTP_MAX_CODE;
    case PROTO_TOTP_DISABLE:
        return password_is_valid(p->data.totp.password) && p->data.totp.code <= PROTO_TOTP_MAX_CODE;
    }
    return false;
}

static bool proto_key_backup_is_encodable(const Packet *p) {
    if (p->data.key_backup.is_from_server) {
        return !p->data.key_backup.has_backup ||
               (p->data.key_backup.updated_at_ms >= 0 && proto_backup_blob_is_valid(p->data.key_backup.blob));
    }
    switch (p->data.key_backup.op) {
    case PROTO_KEY_BACKUP_PUT:    return proto_backup_blob_is_valid(p->data.key_backup.blob);
    case PROTO_KEY_BACKUP_GET:
    case PROTO_KEY_BACKUP_DELETE: return p->data.key_backup.blob.len == 0;
    }
    return false;
}

bool proto_v14_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_SET_PRESENCE:
        return proto_presence_is_settable((uint32_t)p->data.set_presence.presence);
    case PACKET_USER_GROUP_SET: return proto_group_set_is_encodable(p);
    case PACKET_USER_GROUP:     return proto_group_is_encodable(p);
    case PACKET_CHANGE_PASSWORD:
        return p->data.change_password.is_from_server ||
               (password_is_valid(p->data.change_password.old_password) &&
                password_is_valid(p->data.change_password.new_password));
    case PACKET_DELETE_ACCOUNT:
        return p->data.delete_account.is_from_server || password_is_valid(p->data.delete_account.password);
    case PACKET_TOTP: return proto_totp_is_encodable(p);
    case PACKET_TOTP_VERIFY:
        if (p->data.totp_verify.is_from_server) {
            return true;
        }
        return p->data.totp_verify.is_recovery
                   ? reset_code_is_valid(str_make(p->data.totp_verify.recovery_code, RESET_CODE_CHARS))
                   : p->data.totp_verify.code <= PROTO_TOTP_MAX_CODE;
    case PACKET_KEY_BACKUP: return proto_key_backup_is_encodable(p);
    case PACKET_DEVICE_LINK:
        return p->data.device_link.link_id != 0 &&
               proto_link_data_is_valid(p->data.device_link.step, p->data.device_link.data);
    default:
        return false;
    }
}

// ===========================================================================
// Encoding
// ===========================================================================

static void proto_write_ids(Writer *w, ByteSlice ids) {
    writer_u16(w, (uint16_t)(ids.len / 8u));
    writer_bytes(w, ids.ptr, ids.len);
}

static void proto_write_totp(Writer *w, const Packet *p) {
    if (p->data.totp.is_from_server) {
        writer_u8(w, (uint8_t)p->data.totp.state);
        if (p->data.totp.state == PROTO_TOTP_STATE_PENDING) {
            writer_bytes(w, p->data.totp.secret, PROTO_TOTP_SECRET_BYTES);
        } else if (p->data.totp.state == PROTO_TOTP_STATE_ENABLED) {
            writer_u8(w, p->data.totp.recovery_count);
            for (uint8_t i = 0; i < p->data.totp.recovery_count; i++) {
                writer_bytes(w, p->data.totp.recovery_codes[i], RESET_CODE_CHARS);
            }
        }
        return;
    }
    writer_u8(w, (uint8_t)p->data.totp.action);
    if (p->data.totp.action != PROTO_TOTP_CONFIRM) {
        writer_short_text(w, p->data.totp.password);
    }
    if (p->data.totp.action != PROTO_TOTP_BEGIN) {
        writer_u32(w, p->data.totp.code);
    }
}

static void proto_write_totp_verify(Writer *w, const Packet *p) {
    if (p->data.totp_verify.is_from_server) {
        writer_u8(w, p->data.totp_verify.is_retry ? 1u : 0u);
        return;
    }
    writer_u8(w, p->data.totp_verify.is_recovery ? 1u : 0u);
    if (p->data.totp_verify.is_recovery) {
        writer_bytes(w, p->data.totp_verify.recovery_code, RESET_CODE_CHARS);
    } else {
        writer_u32(w, p->data.totp_verify.code);
    }
}

static void proto_write_key_backup(Writer *w, const Packet *p) {
    if (p->data.key_backup.is_from_server) {
        writer_u8(w, p->data.key_backup.has_backup ? 1u : 0u);
        if (p->data.key_backup.has_backup) {
            writer_u64(w, (uint64_t)p->data.key_backup.updated_at_ms);
            writer_u16(w, (uint16_t)p->data.key_backup.blob.len);
            writer_bytes(w, p->data.key_backup.blob.ptr, p->data.key_backup.blob.len);
        }
        return;
    }
    writer_u8(w, (uint8_t)p->data.key_backup.op);
    if (p->data.key_backup.op == PROTO_KEY_BACKUP_PUT) {
        writer_u16(w, (uint16_t)p->data.key_backup.blob.len);
        writer_bytes(w, p->data.key_backup.blob.ptr, p->data.key_backup.blob.len);
    }
}

void proto_v14_write_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_SET_PRESENCE:
        writer_u8(w, (uint8_t)p->data.set_presence.presence);
        break;
    case PACKET_USER_GROUP_SET:
        writer_u64(w, p->data.user_group_set.group_id);
        writer_u8(w, p->data.user_group_set.is_delete ? 1u : 0u);
        writer_short_text(w, p->data.user_group_set.name);
        proto_write_ids(w, p->data.user_group_set.member_ids);
        break;
    case PACKET_USER_GROUP:
        writer_u64(w, p->data.user_group.group_id);
        writer_u64(w, p->data.user_group.creator_id);
        writer_name(w, p->data.user_group.name);
        writer_u8(w, p->data.user_group.is_deleted ? 1u : 0u);
        proto_write_ids(w, p->data.user_group.member_ids);
        break;
    case PACKET_CHANGE_PASSWORD:
        if (p->data.change_password.is_from_server) {
            writer_bytes(w, p->data.change_password.token, PROTO_TOKEN_BYTES);
        } else {
            writer_short_text(w, p->data.change_password.old_password);
            writer_short_text(w, p->data.change_password.new_password);
        }
        break;
    case PACKET_DELETE_ACCOUNT:
        if (!p->data.delete_account.is_from_server) {
            writer_short_text(w, p->data.delete_account.password);
        }
        break;
    case PACKET_TOTP:        proto_write_totp(w, p); break;
    case PACKET_TOTP_VERIFY: proto_write_totp_verify(w, p); break;
    case PACKET_KEY_BACKUP:  proto_write_key_backup(w, p); break;
    case PACKET_DEVICE_LINK:
        writer_u64(w, p->data.device_link.link_id);
        writer_u8(w, (uint8_t)p->data.device_link.step);
        writer_u16(w, (uint16_t)p->data.device_link.data.len);
        writer_bytes(w, p->data.device_link.data.ptr, p->data.device_link.data.len);
        break;
    default:
        break;
    }
}

void proto_v14_frame_header(const Packet *p, ProtoFrameHeader *hdr) {
    switch (p->type) {
    case PACKET_USER_GROUP_SET:
        hdr->message_id = p->data.user_group_set.group_id;
        break;
    case PACKET_USER_GROUP:
        hdr->message_id = p->data.user_group.group_id;
        break;
    case PACKET_KEY_BACKUP:
        hdr->flags |= (uint8_t)PROTO_FLAG_E2EE;  // The blob is opaque to the hub.
        break;
    case PACKET_DEVICE_LINK:
        hdr->message_id = p->data.device_link.link_id;
        hdr->flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    default:
        break;
    }
}

// ===========================================================================
// Decoding
// ===========================================================================

static bool reader_ids(Reader *r, ByteSlice *out) {
    uint16_t count = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &count) || count > PROTO_MAX_GROUP_MEMBERS ||
        !reader_take(r, (size_t)count * 8u, &bytes)) {
        return false;
    }
    *out = bytes_make(bytes, (size_t)count * 8u);
    return true;
}

static bool reader_password(Reader *r, StrSlice *out) {
    return reader_short_text(r, PASSWORD_MAX_BYTES, out) && password_is_valid(*out);
}

static bool reader_totp_code(Reader *r, uint32_t *out) {
    return reader_u32(r, out) && *out <= PROTO_TOTP_MAX_CODE;
}

static bool reader_recovery_code(Reader *r, char out[RESET_CODE_CHARS]) {
    const uint8_t *bytes = NULL;
    if (!reader_take(r, RESET_CODE_CHARS, &bytes) ||
        !reset_code_is_valid(str_make((const char *)bytes, RESET_CODE_CHARS))) {
        return false;
    }
    memcpy(out, bytes, RESET_CODE_CHARS);
    return true;
}

static bool reader_blob16(Reader *r, ByteSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len == 0 || len > PROTO_MAX_KEY_BACKUP_BYTES || !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = bytes_make(bytes, len);
    return true;
}

static bool reader_device_link(Reader *r, Packet *p) {
    uint8_t step = 0;
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_id(r, &p->data.device_link.link_id) || !reader_u8(r, &step) || !proto_link_step_is_known(step) ||
        !reader_u16(r, &len) || len > PROTO_MAX_DEVICE_LINK_BYTES || !reader_take(r, len, &bytes)) {
        return false;
    }
    p->data.device_link.step = (ProtoDeviceLinkStep)step;
    p->data.device_link.data = bytes_make(bytes, len);
    return proto_link_data_is_valid(p->data.device_link.step, p->data.device_link.data);
}

static bool reader_group_set(Reader *r, Packet *p) {
    if (!reader_u64(r, &p->data.user_group_set.group_id) || !reader_bool(r, &p->data.user_group_set.is_delete) ||
        !reader_short_text(r, PROTO_MAX_NAME_BYTES, &p->data.user_group_set.name) ||
        !reader_ids(r, &p->data.user_group_set.member_ids)) {
        return false;
    }
    return proto_group_set_is_encodable(p);
}

static bool reader_totp_to_server(Reader *r, Packet *p) {
    uint8_t action = 0;
    if (!reader_u8(r, &action) || action > (uint8_t)PROTO_TOTP_DISABLE) {
        return false;
    }
    p->data.totp.action = (ProtoTotpAction)action;
    if (p->data.totp.action != PROTO_TOTP_CONFIRM && !reader_password(r, &p->data.totp.password)) {
        return false;
    }
    return p->data.totp.action == PROTO_TOTP_BEGIN || reader_totp_code(r, &p->data.totp.code);
}

static bool reader_key_backup_to_server(Reader *r, Packet *p) {
    uint8_t op = 0;
    if (!reader_u8(r, &op) || op > (uint8_t)PROTO_KEY_BACKUP_DELETE) {
        return false;
    }
    p->data.key_backup.op = (ProtoKeyBackupOp)op;
    return p->data.key_backup.op != PROTO_KEY_BACKUP_PUT || reader_blob16(r, &p->data.key_backup.blob);
}

bool proto_v14_decode_to_server(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_SET_PRESENCE: {
        uint8_t presence = 0;
        if (!reader_u8(r, &presence) || !proto_presence_is_settable(presence)) {
            return false;
        }
        p->data.set_presence.presence = (ProtoPresence)presence;
        return true;
    }
    case PACKET_USER_GROUP_SET: return reader_group_set(r, p);
    case PACKET_CHANGE_PASSWORD:
        return reader_password(r, &p->data.change_password.old_password) &&
               reader_password(r, &p->data.change_password.new_password);
    case PACKET_DELETE_ACCOUNT: return reader_password(r, &p->data.delete_account.password);
    case PACKET_TOTP:           return reader_totp_to_server(r, p);
    case PACKET_TOTP_VERIFY:
        if (!reader_bool(r, &p->data.totp_verify.is_recovery)) {
            return false;
        }
        return p->data.totp_verify.is_recovery ? reader_recovery_code(r, p->data.totp_verify.recovery_code)
                                               : reader_totp_code(r, &p->data.totp_verify.code);
    case PACKET_KEY_BACKUP:  return reader_key_backup_to_server(r, p);
    case PACKET_DEVICE_LINK: return reader_device_link(r, p);
    default:                 return false;
    }
}

static bool reader_group(Reader *r, Packet *p) {
    if (!reader_id(r, &p->data.user_group.group_id) || !reader_id(r, &p->data.user_group.creator_id) ||
        !reader_name(r, &p->data.user_group.name) || !reader_bool(r, &p->data.user_group.is_deleted) ||
        !reader_ids(r, &p->data.user_group.member_ids)) {
        return false;
    }
    return proto_group_is_encodable(p);
}

static bool reader_totp_to_client(Reader *r, Packet *p) {
    uint8_t state = 0;
    p->data.totp.is_from_server = true;
    if (!reader_u8(r, &state) || state > (uint8_t)PROTO_TOTP_STATE_DISABLED) {
        return false;
    }
    p->data.totp.state = (ProtoTotpState)state;
    if (p->data.totp.state == PROTO_TOTP_STATE_PENDING) {
        return reader_fixed_bytes(r, p->data.totp.secret, PROTO_TOTP_SECRET_BYTES);
    }
    if (p->data.totp.state == PROTO_TOTP_STATE_DISABLED) {
        return true;
    }
    if (!reader_u8(r, &p->data.totp.recovery_count) || p->data.totp.recovery_count > PROTO_TOTP_RECOVERY_CODES) {
        return false;
    }
    for (uint8_t i = 0; i < p->data.totp.recovery_count; i++) {
        if (!reader_recovery_code(r, p->data.totp.recovery_codes[i])) {
            return false;
        }
    }
    return true;
}

static bool reader_key_backup_to_client(Reader *r, Packet *p) {
    p->data.key_backup.is_from_server = true;
    if (!reader_bool(r, &p->data.key_backup.has_backup)) {
        return false;
    }
    return !p->data.key_backup.has_backup ||
           (reader_time_ms(r, &p->data.key_backup.updated_at_ms) && reader_blob16(r, &p->data.key_backup.blob));
}

bool proto_v14_decode_to_client(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_USER_GROUP: return reader_group(r, p);
    case PACKET_CHANGE_PASSWORD:
        p->data.change_password.is_from_server = true;
        return reader_fixed_bytes(r, p->data.change_password.token, PROTO_TOKEN_BYTES);
    case PACKET_DELETE_ACCOUNT:
        p->data.delete_account.is_from_server = true;
        return true;  // Empty body.
    case PACKET_TOTP: return reader_totp_to_client(r, p);
    case PACKET_TOTP_VERIFY:
        p->data.totp_verify.is_from_server = true;
        return reader_bool(r, &p->data.totp_verify.is_retry);
    case PACKET_KEY_BACKUP:  return reader_key_backup_to_client(r, p);
    case PACKET_DEVICE_LINK: return reader_device_link(r, p);
    default:                 return false;
    }
}
