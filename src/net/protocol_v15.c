// Wire protocol v15 (Part 16): channel metadata and lifecycle, the channel
// browser, group DMs, guest invites, the encrypted sidebar layout and the
// per-channel E2EE document log (Canvases, Lists, Bookmarks bar and the
// document key shares). See documentation/protocol_v15.md.
//
// Same rules as protocol.c: decoders reject truncated bodies, trailing
// bytes, zero ids where an id is required, booleans other than 0/1 and
// unknown enum values; encoders refuse anything their own decoder would.

#include <string.h>

#include "net/protocol_internal.h"

// ===========================================================================
// Field validation (public)
// ===========================================================================

bool proto_topic_is_valid(StrSlice topic) {
    if (topic.len == 0) {
        return true;
    }
    if (topic.ptr == NULL || topic.len > PROTO_MAX_TOPIC_BYTES) {
        return false;
    }
    return utf8_is_valid(topic.ptr, topic.len) && !str_has_control_chars(topic, false);
}

bool proto_description_is_valid(StrSlice description) {
    if (description.len == 0) {
        return true;
    }
    if (description.ptr == NULL || description.len > PROTO_MAX_DESCRIPTION_BYTES) {
        return false;
    }
    return utf8_is_valid(description.ptr, description.len) && !str_has_control_chars(description, true);
}

bool proto_peer_label_is_valid(StrSlice label) {
    if (label.ptr == NULL || label.len == 0 || label.len > PROTO_MAX_PEER_LABEL_BYTES) {
        return false;
    }
    for (size_t i = 0; i < label.len; i++) {
        char c = label.ptr[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!is_ok) {
            return false;
        }
    }
    return true;
}

bool proto_remote_user_name_is_valid(StrSlice name) {
    if (name.ptr == NULL || name.len < 3 || name.len > PROTO_MAX_NAME_BYTES) {
        return false;
    }
    size_t at = name.len;
    for (size_t i = 0; i < name.len; i++) {
        if (name.ptr[i] == '@') {
            at = i;
            break;
        }
    }
    if (at == name.len) {
        return false;
    }
    StrSlice local = str_make(name.ptr, at);
    StrSlice label = str_make(name.ptr + at + 1, name.len - at - 1);
    return proto_user_name_is_valid(local) && proto_peer_label_is_valid(label);
}

// ===========================================================================
// Shared helpers (protocol_internal.h)
// ===========================================================================

bool proto_visibility_is_known(uint32_t visibility) {
    return visibility == (uint32_t)PROTO_VISIBILITY_PUBLIC || visibility == (uint32_t)PROTO_VISIBILITY_PRIVATE;
}

bool proto_user_packet_name_is_valid(bool is_remote, StrSlice name) {
    return is_remote ? proto_remote_user_name_is_valid(name) : proto_user_name_is_valid(name);
}

uint8_t proto_user_flags(const Packet *p) {
    uint8_t flags = 0;
    if (p->data.user.is_deactivated) {
        flags |= (uint8_t)PROTO_USER_DEACTIVATED;
    }
    if (p->data.user.is_guest) {
        flags |= (uint8_t)PROTO_USER_GUEST;
    }
    if (p->data.user.is_remote) {
        flags |= (uint8_t)PROTO_USER_REMOTE;
    }
    return flags;
}

// Strictly increasing non-zero big-endian ids, count within [min, max].
static bool proto_v15_ids_are_valid(ByteSlice ids, size_t min_count, size_t max_count) {
    if (ids.len % 8u != 0 || (ids.len > 0 && ids.ptr == NULL)) {
        return false;
    }
    size_t count = ids.len / 8u;
    if (count < min_count || count > max_count) {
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

// ===========================================================================
// CHANNEL tail
// ===========================================================================

// A DM or group DM is private, unarchivable, never shared, and has neither
// topic nor description. A SHARED channel always names its crypto id.
bool proto_v15_channel_tail_is_valid(const Packet *p) {
    uint8_t flags = p->data.channel.flags;
    if (!proto_visibility_is_known((uint32_t)p->data.channel.visibility) ||
        (flags & ~(uint8_t)PROTO_CHANNEL_FLAGS_MASK) != 0 || !proto_topic_is_valid(p->data.channel.topic) ||
        !proto_description_is_valid(p->data.channel.description)) {
        return false;
    }
    bool is_shared = (flags & (uint8_t)PROTO_CHANNEL_SHARED) != 0;
    if (is_shared != (p->data.channel.crypto_id != 0)) {
        return false;
    }
    if (p->data.channel.kind == PROTO_CHANNEL_NAMED) {
        return true;
    }
    return p->data.channel.visibility == PROTO_VISIBILITY_PRIVATE && flags == 0 &&
           p->data.channel.topic.len == 0 && p->data.channel.description.len == 0;
}

static void writer_text16(Writer *w, StrSlice text) {
    writer_u16(w, (uint16_t)text.len);
    writer_bytes(w, text.ptr, text.len);
}

static bool reader_text16(Reader *r, size_t max_len, StrSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len > max_len || !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = str_make((const char *)bytes, len);
    return true;
}

void proto_v15_write_channel_tail(Writer *w, const Packet *p) {
    writer_u8(w, (uint8_t)p->data.channel.visibility);
    writer_u8(w, p->data.channel.flags);
    writer_u64(w, p->data.channel.creator_id);
    writer_short_text(w, p->data.channel.topic);
    writer_text16(w, p->data.channel.description);
    writer_u64(w, p->data.channel.docs_rev);
    writer_u32(w, p->data.channel.member_epoch);
    writer_u64(w, p->data.channel.crypto_id);
}

bool proto_v15_read_channel_tail(Reader *r, Packet *p) {
    uint8_t visibility = 0;
    if (!reader_u8(r, &visibility) || !proto_visibility_is_known(visibility) ||
        !reader_u8(r, &p->data.channel.flags) || !reader_u64(r, &p->data.channel.creator_id) ||
        !reader_short_text(r, PROTO_MAX_TOPIC_BYTES, &p->data.channel.topic) ||
        !reader_text16(r, PROTO_MAX_DESCRIPTION_BYTES, &p->data.channel.description) ||
        !reader_u64(r, &p->data.channel.docs_rev) || !reader_u32(r, &p->data.channel.member_epoch) ||
        !reader_u64(r, &p->data.channel.crypto_id)) {
        return false;
    }
    p->data.channel.visibility = (ProtoVisibility)visibility;
    return proto_v15_channel_tail_is_valid(p);
}

// ===========================================================================
// Validation of the v15 packets
// ===========================================================================

bool proto_v15_owns(PacketType type) {
    switch (type) {
    case PACKET_CHANNEL_LIST_PUBLIC:
    case PACKET_CHANNEL_JOIN:
    case PACKET_CHANNEL_UPDATE:
    case PACKET_OPEN_GROUP_DM:
    case PACKET_CONVERT_GROUP_DM:
    case PACKET_GUEST_INVITE_CREATE:
    case PACKET_DOC_SYNC:
    case PACKET_SIDEBAR_SYNC:
    case PACKET_DOC_OP:
    case PACKET_FED:
    case PACKET_CHANNEL_DIRECTORY:
    case PACKET_CHANNEL_LIST_DONE:
    case PACKET_CHANNEL_REMOVED:
    case PACKET_DOC_SYNC_DONE:
        return true;
    default:
        return false;
    }
}

static bool proto_chupd_op_is_known(uint32_t op) {
    return op >= (uint32_t)PROTO_CHUPD_RENAME && op <= (uint32_t)PROTO_CHUPD_DELETE;
}

static bool proto_channel_update_is_valid(const Packet *p) {
    StrSlice text = p->data.channel_update.text;
    if (p->data.channel_update.channel_id == 0 || !proto_chupd_op_is_known((uint32_t)p->data.channel_update.op)) {
        return false;
    }
    switch (p->data.channel_update.op) {
    case PROTO_CHUPD_RENAME:      return proto_channel_name_is_valid(text);
    case PROTO_CHUPD_TOPIC:       return proto_topic_is_valid(text);
    case PROTO_CHUPD_DESCRIPTION: return proto_description_is_valid(text);
    case PROTO_CHUPD_VISIBILITY:
        return text.len == 0 && proto_visibility_is_known((uint32_t)p->data.channel_update.visibility);
    case PROTO_CHUPD_ARCHIVE:
    case PROTO_CHUPD_UNARCHIVE:
    case PROTO_CHUPD_DELETE:
        return text.len == 0;
    }
    return false;
}

static bool proto_guest_invite_is_valid(const Packet *p) {
    uint64_t ttl = p->data.guest_invite_create.expires_in_ms;
    uint32_t uses = p->data.guest_invite_create.max_uses;
    ProtoGuestKind kind = p->data.guest_invite_create.guest_kind;
    if (ttl > PROTO_MAX_INVITE_TTL_MS || uses > PROTO_MAX_INVITE_USES) {
        return false;
    }
    if (kind != PROTO_GUEST_SINGLE && kind != PROTO_GUEST_MULTI) {
        return false;
    }
    size_t max_count = (kind == PROTO_GUEST_SINGLE) ? 1u : PROTO_MAX_GUEST_CHANNELS;
    return proto_v15_ids_are_valid(p->data.guest_invite_create.channel_ids, 1u, max_count);
}

static bool proto_doc_kind_is_known(uint32_t kind) {
    return kind <= (uint32_t)PROTO_DOC_BOOKMARKS;
}

static bool proto_sealed_is_valid(ByteSlice bytes, size_t max_len) {
    return bytes.ptr != NULL && bytes.len >= 1 && bytes.len <= max_len;
}

// KEYS ops address one member and belong to no document; every other kind
// belongs to a document and addresses nobody.
static bool proto_doc_op_is_valid(const Packet *p) {
    if (p->data.doc_op.channel_id == 0 || p->data.doc_op.key_id == 0 ||
        !proto_doc_kind_is_known((uint32_t)p->data.doc_op.doc_kind) ||
        !proto_sealed_is_valid(p->data.doc_op.ciphertext, PROTO_MAX_DOC_OP_BYTES)) {
        return false;
    }
    bool is_keys = p->data.doc_op.doc_kind == PROTO_DOC_KEYS;
    if (is_keys != (p->data.doc_op.doc_id == 0) || is_keys != (p->data.doc_op.recipient_id != 0) ||
        p->data.doc_op.doc_id > (uint64_t)INT64_MAX) {
        return false;  // Document ids are positive signed 64-bit (they are stored as such).
    }
    if (!p->data.doc_op.is_from_server) {
        return true;
    }
    return p->data.doc_op.seq != 0 && p->data.doc_op.author_id != 0 && p->data.doc_op.sent_at_ms >= 0;
}

static bool proto_directory_is_valid(const Packet *p) {
    return p->data.channel_directory.channel_id != 0 &&
           proto_channel_name_is_valid(p->data.channel_directory.name) &&
           proto_topic_is_valid(p->data.channel_directory.topic) &&
           proto_description_is_valid(p->data.channel_directory.description) &&
           (p->data.channel_directory.flags & ~(uint8_t)PROTO_CHANNEL_FLAGS_MASK) == 0 &&
           p->data.channel_directory.created_at_ms >= 0;
}

bool proto_v15_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_CHANNEL_LIST_PUBLIC: return true;
    case PACKET_CHANNEL_JOIN:        return p->data.channel_join.channel_id != 0;
    case PACKET_CHANNEL_UPDATE:      return proto_channel_update_is_valid(p);
    case PACKET_OPEN_GROUP_DM:
        return proto_v15_ids_are_valid(p->data.open_group_dm.member_ids, PROTO_MIN_GROUP_DM_OTHERS,
                                       PROTO_MAX_GROUP_DM_OTHERS);
    case PACKET_CONVERT_GROUP_DM:
        return p->data.convert_group_dm.channel_id != 0 &&
               proto_channel_name_is_valid(p->data.convert_group_dm.name);
    case PACKET_GUEST_INVITE_CREATE: return proto_guest_invite_is_valid(p);
    case PACKET_DOC_SYNC:            return p->data.doc_sync.channel_id != 0;
    case PACKET_SIDEBAR_SYNC:
        return p->data.sidebar_sync.version != 0 && p->data.sidebar_sync.updated_at_ms >= 0 &&
               proto_sealed_is_valid(p->data.sidebar_sync.blob, PROTO_MAX_SIDEBAR_BLOB_BYTES);
    case PACKET_DOC_OP:              return proto_doc_op_is_valid(p);
    case PACKET_FED:                 return proto_sealed_is_valid(p->data.fed.envelope, PROTO_MAX_FED_BYTES);
    case PACKET_CHANNEL_DIRECTORY:   return proto_directory_is_valid(p);
    case PACKET_CHANNEL_LIST_DONE:   return true;
    case PACKET_CHANNEL_REMOVED:
        return p->data.channel_removed.channel_id != 0 && p->data.channel_removed.by_user_id != 0;
    case PACKET_DOC_SYNC_DONE:       return p->data.doc_sync_done.channel_id != 0;
    default:                         return false;
    }
}

// ===========================================================================
// Encoding
// ===========================================================================

static void proto_v15_write_ids(Writer *w, ByteSlice ids) {
    writer_u16(w, (uint16_t)(ids.len / 8u));
    writer_bytes(w, ids.ptr, ids.len);
}

static void proto_v15_write_channel_update(Writer *w, const Packet *p) {
    writer_u64(w, p->data.channel_update.channel_id);
    writer_u8(w, (uint8_t)p->data.channel_update.op);
    switch (p->data.channel_update.op) {
    case PROTO_CHUPD_RENAME:      writer_name(w, p->data.channel_update.text); break;
    case PROTO_CHUPD_TOPIC:       writer_short_text(w, p->data.channel_update.text); break;
    case PROTO_CHUPD_DESCRIPTION: writer_text16(w, p->data.channel_update.text); break;
    case PROTO_CHUPD_VISIBILITY:  writer_u8(w, (uint8_t)p->data.channel_update.visibility); break;
    case PROTO_CHUPD_ARCHIVE:
    case PROTO_CHUPD_UNARCHIVE:
    case PROTO_CHUPD_DELETE:
        break;
    }
}

static void proto_v15_write_doc_op(Writer *w, const Packet *p) {
    writer_u64(w, p->data.doc_op.channel_id);
    writer_u64(w, p->data.doc_op.doc_id);
    writer_u8(w, (uint8_t)p->data.doc_op.doc_kind);
    writer_u64(w, p->data.doc_op.client_nonce);
    writer_u64(w, p->data.doc_op.recipient_id);
    writer_u32(w, p->data.doc_op.key_id);
    writer_u16(w, (uint16_t)p->data.doc_op.ciphertext.len);
    writer_bytes(w, p->data.doc_op.ciphertext.ptr, p->data.doc_op.ciphertext.len);
    if (p->data.doc_op.is_from_server) {
        writer_u64(w, p->data.doc_op.seq);
        writer_u64(w, p->data.doc_op.author_id);
        writer_u64(w, (uint64_t)p->data.doc_op.sent_at_ms);
        writer_u32(w, p->data.doc_op.member_epoch);
    }
}

static void proto_v15_write_sidebar(Writer *w, const Packet *p) {
    writer_u64(w, p->data.sidebar_sync.version);
    if (p->data.sidebar_sync.is_from_server) {
        writer_u64(w, (uint64_t)p->data.sidebar_sync.updated_at_ms);
    }
    writer_u16(w, (uint16_t)p->data.sidebar_sync.blob.len);
    writer_bytes(w, p->data.sidebar_sync.blob.ptr, p->data.sidebar_sync.blob.len);
}

static void proto_v15_write_directory(Writer *w, const Packet *p) {
    writer_u64(w, p->data.channel_directory.channel_id);
    writer_name(w, p->data.channel_directory.name);
    writer_short_text(w, p->data.channel_directory.topic);
    writer_text16(w, p->data.channel_directory.description);
    writer_u8(w, p->data.channel_directory.flags);
    writer_u8(w, p->data.channel_directory.is_member ? 1u : 0u);
    writer_u32(w, p->data.channel_directory.member_count);
    writer_u64(w, p->data.channel_directory.creator_id);
    writer_u64(w, (uint64_t)p->data.channel_directory.created_at_ms);
}

static void proto_v15_write_requests(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_CHANNEL_JOIN:
        writer_u64(w, p->data.channel_join.channel_id);
        break;
    case PACKET_OPEN_GROUP_DM:
        proto_v15_write_ids(w, p->data.open_group_dm.member_ids);
        break;
    case PACKET_CONVERT_GROUP_DM:
        writer_u64(w, p->data.convert_group_dm.channel_id);
        writer_name(w, p->data.convert_group_dm.name);
        break;
    case PACKET_GUEST_INVITE_CREATE:
        writer_u64(w, p->data.guest_invite_create.expires_in_ms);
        writer_u32(w, p->data.guest_invite_create.max_uses);
        writer_u8(w, (uint8_t)p->data.guest_invite_create.guest_kind);
        proto_v15_write_ids(w, p->data.guest_invite_create.channel_ids);
        break;
    case PACKET_DOC_SYNC:
        writer_u64(w, p->data.doc_sync.channel_id);
        writer_u64(w, p->data.doc_sync.after_seq);
        break;
    default:
        break;
    }
}

void proto_v15_write_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_CHANNEL_UPDATE:    proto_v15_write_channel_update(w, p); break;
    case PACKET_DOC_OP:            proto_v15_write_doc_op(w, p); break;
    case PACKET_SIDEBAR_SYNC:      proto_v15_write_sidebar(w, p); break;
    case PACKET_FED:
        writer_u16(w, (uint16_t)p->data.fed.envelope.len);
        writer_bytes(w, p->data.fed.envelope.ptr, p->data.fed.envelope.len);
        break;
    case PACKET_CHANNEL_DIRECTORY: proto_v15_write_directory(w, p); break;
    case PACKET_CHANNEL_LIST_DONE: writer_u32(w, p->data.channel_list_done.count); break;
    case PACKET_CHANNEL_REMOVED:
        writer_u64(w, p->data.channel_removed.channel_id);
        writer_u64(w, p->data.channel_removed.by_user_id);
        break;
    case PACKET_DOC_SYNC_DONE:
        writer_u64(w, p->data.doc_sync_done.channel_id);
        writer_u64(w, p->data.doc_sync_done.up_to_seq);
        writer_u8(w, p->data.doc_sync_done.has_more ? 1u : 0u);
        break;
    default:
        proto_v15_write_requests(w, p);  // CHANNEL_LIST_PUBLIC writes nothing.
        break;
    }
}

void proto_v15_frame_header(const Packet *p, ProtoFrameHeader *hdr) {
    switch (p->type) {
    case PACKET_CHANNEL_JOIN:      hdr->channel_id = p->data.channel_join.channel_id; break;
    case PACKET_CHANNEL_UPDATE:    hdr->channel_id = p->data.channel_update.channel_id; break;
    case PACKET_CONVERT_GROUP_DM:  hdr->channel_id = p->data.convert_group_dm.channel_id; break;
    case PACKET_DOC_SYNC:          hdr->channel_id = p->data.doc_sync.channel_id; break;
    case PACKET_CHANNEL_DIRECTORY: hdr->channel_id = p->data.channel_directory.channel_id; break;
    case PACKET_CHANNEL_REMOVED:   hdr->channel_id = p->data.channel_removed.channel_id; break;
    case PACKET_DOC_SYNC_DONE:
        hdr->channel_id = p->data.doc_sync_done.channel_id;
        hdr->message_id = p->data.doc_sync_done.up_to_seq;
        break;
    case PACKET_DOC_OP:
        hdr->channel_id = p->data.doc_op.channel_id;
        hdr->message_id = p->data.doc_op.is_from_server ? p->data.doc_op.seq : p->data.doc_op.client_nonce;
        hdr->flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    case PACKET_SIDEBAR_SYNC:
        hdr->message_id = p->data.sidebar_sync.version;
        hdr->flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    default:
        break;
    }
}

// ===========================================================================
// Decoding
// ===========================================================================

static bool reader_v15_ids(Reader *r, ByteSlice *out) {
    uint16_t count = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &count) || count > PROTO_MAX_GUEST_CHANNELS ||
        !reader_take(r, (size_t)count * 8u, &bytes)) {
        return false;
    }
    *out = bytes_make(bytes, (size_t)count * 8u);
    return true;
}

static bool reader_sealed16(Reader *r, size_t max_len, ByteSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len == 0 || len > max_len || !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = bytes_make(bytes, len);
    return true;
}

static bool reader_channel_update(Reader *r, Packet *p) {
    uint8_t op = 0;
    uint8_t visibility = 0;
    if (!reader_id(r, &p->data.channel_update.channel_id) || !reader_u8(r, &op) || !proto_chupd_op_is_known(op)) {
        return false;
    }
    p->data.channel_update.op = (ProtoChannelUpdateOp)op;
    bool ok = true;
    switch (p->data.channel_update.op) {
    case PROTO_CHUPD_RENAME:      ok = reader_name(r, &p->data.channel_update.text); break;
    case PROTO_CHUPD_TOPIC:
        ok = reader_short_text(r, PROTO_MAX_TOPIC_BYTES, &p->data.channel_update.text);
        break;
    case PROTO_CHUPD_DESCRIPTION:
        ok = reader_text16(r, PROTO_MAX_DESCRIPTION_BYTES, &p->data.channel_update.text);
        break;
    case PROTO_CHUPD_VISIBILITY:
        ok = reader_u8(r, &visibility) && proto_visibility_is_known(visibility);
        p->data.channel_update.visibility = (ProtoVisibility)visibility;
        break;
    case PROTO_CHUPD_ARCHIVE:
    case PROTO_CHUPD_UNARCHIVE:
    case PROTO_CHUPD_DELETE:
        break;
    }
    return ok && proto_channel_update_is_valid(p);
}

static bool reader_doc_op(Reader *r, Packet *p, bool is_from_server) {
    uint8_t kind = 0;
    p->data.doc_op.is_from_server = is_from_server;
    if (!reader_id(r, &p->data.doc_op.channel_id) || !reader_u64(r, &p->data.doc_op.doc_id) ||
        !reader_u8(r, &kind) || !proto_doc_kind_is_known(kind) || !reader_u64(r, &p->data.doc_op.client_nonce) ||
        !reader_u64(r, &p->data.doc_op.recipient_id) || !reader_u32(r, &p->data.doc_op.key_id) ||
        !reader_sealed16(r, PROTO_MAX_DOC_OP_BYTES, &p->data.doc_op.ciphertext)) {
        return false;
    }
    p->data.doc_op.doc_kind = (ProtoDocKind)kind;
    if (is_from_server &&
        (!reader_id(r, &p->data.doc_op.seq) || !reader_id(r, &p->data.doc_op.author_id) ||
         !reader_time_ms(r, &p->data.doc_op.sent_at_ms) || !reader_u32(r, &p->data.doc_op.member_epoch))) {
        return false;
    }
    return proto_doc_op_is_valid(p);
}

static bool reader_sidebar(Reader *r, Packet *p, bool is_from_server) {
    p->data.sidebar_sync.is_from_server = is_from_server;
    if (!reader_id(r, &p->data.sidebar_sync.version)) {
        return false;
    }
    if (is_from_server && !reader_time_ms(r, &p->data.sidebar_sync.updated_at_ms)) {
        return false;
    }
    return reader_sealed16(r, PROTO_MAX_SIDEBAR_BLOB_BYTES, &p->data.sidebar_sync.blob);
}

static bool reader_guest_invite(Reader *r, Packet *p) {
    uint8_t kind = 0;
    if (!reader_u64(r, &p->data.guest_invite_create.expires_in_ms) ||
        !reader_u32(r, &p->data.guest_invite_create.max_uses) || !reader_u8(r, &kind) ||
        kind > (uint8_t)PROTO_GUEST_MULTI || !reader_v15_ids(r, &p->data.guest_invite_create.channel_ids)) {
        return false;
    }
    p->data.guest_invite_create.guest_kind = (ProtoGuestKind)kind;
    return proto_guest_invite_is_valid(p);
}

bool proto_v15_decode_to_server(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_CHANNEL_LIST_PUBLIC: return true;  // Empty body.
    case PACKET_CHANNEL_JOIN:        return reader_id(r, &p->data.channel_join.channel_id);
    case PACKET_CHANNEL_UPDATE:      return reader_channel_update(r, p);
    case PACKET_OPEN_GROUP_DM:
        return reader_v15_ids(r, &p->data.open_group_dm.member_ids) && proto_v15_is_encodable(p);
    case PACKET_CONVERT_GROUP_DM:
        return reader_id(r, &p->data.convert_group_dm.channel_id) &&
               reader_name(r, &p->data.convert_group_dm.name) &&
               proto_channel_name_is_valid(p->data.convert_group_dm.name);
    case PACKET_GUEST_INVITE_CREATE: return reader_guest_invite(r, p);
    case PACKET_DOC_SYNC:
        return reader_id(r, &p->data.doc_sync.channel_id) && reader_u64(r, &p->data.doc_sync.after_seq);
    case PACKET_SIDEBAR_SYNC:        return reader_sidebar(r, p, false);
    case PACKET_DOC_OP:              return reader_doc_op(r, p, false);
    case PACKET_FED:                 return reader_sealed16(r, PROTO_MAX_FED_BYTES, &p->data.fed.envelope);
    default:                         return false;
    }
}

static bool reader_directory(Reader *r, Packet *p) {
    if (!reader_id(r, &p->data.channel_directory.channel_id) || !reader_name(r, &p->data.channel_directory.name) ||
        !reader_short_text(r, PROTO_MAX_TOPIC_BYTES, &p->data.channel_directory.topic) ||
        !reader_text16(r, PROTO_MAX_DESCRIPTION_BYTES, &p->data.channel_directory.description) ||
        !reader_u8(r, &p->data.channel_directory.flags) || !reader_bool(r, &p->data.channel_directory.is_member) ||
        !reader_u32(r, &p->data.channel_directory.member_count) ||
        !reader_u64(r, &p->data.channel_directory.creator_id) ||
        !reader_time_ms(r, &p->data.channel_directory.created_at_ms)) {
        return false;
    }
    return proto_directory_is_valid(p);
}

bool proto_v15_decode_to_client(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_SIDEBAR_SYNC:      return reader_sidebar(r, p, true);
    case PACKET_DOC_OP:            return reader_doc_op(r, p, true);
    case PACKET_FED:               return reader_sealed16(r, PROTO_MAX_FED_BYTES, &p->data.fed.envelope);
    case PACKET_CHANNEL_DIRECTORY: return reader_directory(r, p);
    case PACKET_CHANNEL_LIST_DONE: return reader_u32(r, &p->data.channel_list_done.count);
    case PACKET_CHANNEL_REMOVED:
        return reader_id(r, &p->data.channel_removed.channel_id) &&
               reader_id(r, &p->data.channel_removed.by_user_id);
    case PACKET_DOC_SYNC_DONE:
        return reader_id(r, &p->data.doc_sync_done.channel_id) &&
               reader_u64(r, &p->data.doc_sync_done.up_to_seq) &&
               reader_bool(r, &p->data.doc_sync_done.has_more);
    default:
        return false;
    }
}
