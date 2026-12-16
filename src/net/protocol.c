#include "net/protocol.h"
#include "net/protocol_internal.h"

#include <string.h>

#include "core/emoji_data.h"

static const uint8_t PROTO_MAGIC[4] = {'C', 'L', 'K', '1'};

// --- Big-endian helpers -----------------------------------------------------

static void be_put_u16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)(value >> 8);
    out[1] = (uint8_t)(value);
}

static void be_put_u32(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)(value);
}

static void be_put_u64(uint8_t *out, uint64_t value) {
    for (size_t i = 0; i < 8; i++) {
        out[i] = (uint8_t)(value >> (56u - 8u * i));
    }
}

static uint32_t be_get_u32(const uint8_t *in) {
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) | ((uint32_t)in[2] << 8) |
           (uint32_t)in[3];
}

bool reader_take(Reader *r, size_t count, const uint8_t **out) {
    if (count > r->data.len - r->pos) {
        return false;
    }
    *out = &r->data.ptr[r->pos];
    r->pos += count;
    return true;
}

bool reader_u8(Reader *r, uint8_t *out) {
    const uint8_t *p = NULL;
    if (!reader_take(r, 1, &p)) {
        return false;
    }
    *out = p[0];
    return true;
}

bool reader_u16(Reader *r, uint16_t *out) {
    const uint8_t *p = NULL;
    if (!reader_take(r, 2, &p)) {
        return false;
    }
    *out = (uint16_t)(((unsigned)p[0] << 8) | p[1]);
    return true;
}

bool reader_u32(Reader *r, uint32_t *out) {
    const uint8_t *p = NULL;
    if (!reader_take(r, 4, &p)) {
        return false;
    }
    *out = be_get_u32(p);
    return true;
}

bool reader_u64(Reader *r, uint64_t *out) {
    const uint8_t *p = NULL;
    if (!reader_take(r, 8, &p)) {
        return false;
    }
    uint64_t value = 0;
    for (size_t i = 0; i < 8; i++) {
        value = (value << 8) | p[i];
    }
    *out = value;
    return true;
}

static bool reader_is_done(const Reader *r) {
    return r->pos == r->data.len;
}

// --- Validation -------------------------------------------------------------

static bool proto_is_ascii_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool proto_user_name_is_valid(StrSlice name) {
    if (name.ptr == NULL || name.len == 0 || name.len > PROTO_MAX_NAME_BYTES) {
        return false;
    }
    for (size_t i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        if (!proto_is_ascii_alnum(c) && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

bool proto_channel_name_is_valid(StrSlice name) {
    if (name.ptr == NULL || name.len == 0 || name.len > PROTO_MAX_NAME_BYTES) {
        return false;
    }
    for (size_t i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!is_ok) {
            return false;
        }
    }
    return true;
}

bool proto_text_is_valid(StrSlice text) {
    if (text.len == 0 || text.len > PROTO_MAX_TEXT_BYTES) {
        return false;
    }
    return utf8_is_valid(text.ptr, text.len) && !str_has_control_chars(text, true);
}

bool proto_caption_is_valid(StrSlice text) {
    return text.len == 0 || proto_text_is_valid(text);
}

bool proto_workspace_name_is_valid(StrSlice name) {
    if (name.ptr == NULL || name.len == 0 || name.len > PROTO_MAX_WORKSPACE_NAME_BYTES) {
        return false;
    }
    if (name.ptr[0] == ' ' || name.ptr[name.len - 1] == ' ') {
        return false;
    }
    return utf8_is_valid(name.ptr, name.len) && !str_has_control_chars(name, false);
}

bool proto_server_version_is_valid(StrSlice version) {
    if (version.ptr == NULL || version.len == 0 || version.len > PROTO_MAX_SERVER_VERSION_BYTES) {
        return false;
    }
    for (size_t i = 0; i < version.len; i++) {
        unsigned char c = (unsigned char)version.ptr[i];
        if (c <= 0x20u || c >= 0x7Fu) {
            return false;
        }
    }
    return true;
}

bool proto_group_name_is_valid(StrSlice name) {
    if (!proto_channel_name_is_valid(name)) {
        return false;
    }
    // @here, @channel and @everyone are broadcast mentions, never groups.
    return !str_equals(name, str_from_cstr("here")) && !str_equals(name, str_from_cstr("channel")) &&
           !str_equals(name, str_from_cstr("everyone"));
}

size_t proto_ids_count(ByteSlice ids) {
    return ids.len / 8u;
}

uint64_t proto_ids_at(ByteSlice ids, size_t index) {
    if (ids.ptr == NULL || index >= ids.len / 8u) {
        return 0;
    }
    uint64_t value = 0;
    for (size_t i = 0; i < 8u; i++) {
        value = (value << 8) | ids.ptr[index * 8u + i];
    }
    return value;
}

void proto_ids_write(const uint64_t *ids, size_t count, uint8_t *out) {
    for (size_t i = 0; i < count; i++) {
        be_put_u64(&out[i * 8u], ids[i]);
    }
}

size_t proto_message_packet_bytes(size_t text_len, const Attachment *attachment_or_null) {
    size_t bytes = 1u + 8u * 4u + 2u + text_len + 1u;
    if (attachment_or_null != NULL) {
        bytes += PROTO_ATTACHMENT_MAX_BYTES - ATTACH_MAX_NAME_BYTES + attachment_or_null->name_len;
    }
    return bytes;
}

ErrCode proto_error_to_err(ProtoError code) {
    switch (code) {
    case PROTO_ERR_NAME_TAKEN:     return ERR_NAME_TAKEN;
    case PROTO_ERR_AUTH_FAILED:    return ERR_AUTH_FAILED;
    case PROTO_ERR_FORBIDDEN:      return ERR_FORBIDDEN;
    case PROTO_ERR_NO_SUCH_USER:   return ERR_NOT_FOUND;
    case PROTO_ERR_CHANNEL_EXISTS: return ERR_ALREADY_EXISTS;
    case PROTO_ERR_RATE_LIMITED:   return ERR_RATE_LIMITED;
    case PROTO_ERR_LIMIT_REACHED:  return ERR_LIMIT_REACHED;
    case PROTO_ERR_BLOB_INVALID:   return ERR_INTEGRITY;
    case PROTO_ERR_TOO_LARGE:      return ERR_TOO_LARGE;
    case PROTO_ERR_BUSY:           return ERR_BUSY;
    case PROTO_ERR_NO_SUCH_BLOB:   return ERR_NO_SUCH_BLOB;
    case PROTO_ERR_UNKNOWN_EMOJI:  return ERR_UNKNOWN_EMOJI;
    case PROTO_ERR_EMOTE_EXISTS:   return ERR_EMOTE_EXISTS;
    case PROTO_ERR_SESSION_EXPIRED: return ERR_SESSION_EXPIRED;
    case PROTO_ERR_BAD_IMAGE:      return ERR_UNSUPPORTED_FORMAT;
    case PROTO_ERR_CALL_BUSY:      return ERR_CALL_BUSY;
    case PROTO_ERR_NO_SUCH_CALL:   return ERR_NO_SUCH_CALL;
    case PROTO_ERR_PEER_OFFLINE:   return ERR_PEER_OFFLINE;
    case PROTO_ERR_INVALID_INVITE: return ERR_INVALID_INVITE;
    case PROTO_ERR_REGISTRATION_CLOSED: return ERR_REGISTRATION_CLOSED;
    case PROTO_ERR_ARCHIVED:       return ERR_ARCHIVED;
    case PROTO_ERR_ACCOUNT_DISABLED: return ERR_ACCOUNT_DISABLED;
    case PROTO_ERR_POSTING_RESTRICTED: return ERR_POSTING_RESTRICTED;
    case PROTO_ERR_INFO_BARRIER:   return ERR_INFO_BARRIER;
    }
    return ERR_MALFORMED_PACKET;
}

ProtoError proto_error_from_err(ErrCode err) {
    switch (err) {
    case ERR_NAME_TAKEN:     return PROTO_ERR_NAME_TAKEN;
    case ERR_AUTH_FAILED:    return PROTO_ERR_AUTH_FAILED;
    case ERR_NOT_FOUND:      return PROTO_ERR_NO_SUCH_USER;
    case ERR_ALREADY_EXISTS: return PROTO_ERR_CHANNEL_EXISTS;
    case ERR_RATE_LIMITED:   return PROTO_ERR_RATE_LIMITED;
    case ERR_LIMIT_REACHED:  return PROTO_ERR_LIMIT_REACHED;
    case ERR_INTEGRITY:      return PROTO_ERR_BLOB_INVALID;
    case ERR_TOO_LARGE:      return PROTO_ERR_TOO_LARGE;
    case ERR_BUSY:           return PROTO_ERR_BUSY;
    case ERR_NO_SUCH_BLOB:   return PROTO_ERR_NO_SUCH_BLOB;
    case ERR_UNKNOWN_EMOJI:  return PROTO_ERR_UNKNOWN_EMOJI;
    case ERR_EMOTE_EXISTS:   return PROTO_ERR_EMOTE_EXISTS;
    case ERR_SESSION_EXPIRED: return PROTO_ERR_SESSION_EXPIRED;
    case ERR_UNSUPPORTED_FORMAT: return PROTO_ERR_BAD_IMAGE;
    case ERR_CALL_BUSY:      return PROTO_ERR_CALL_BUSY;
    case ERR_NO_SUCH_CALL:   return PROTO_ERR_NO_SUCH_CALL;
    case ERR_PEER_OFFLINE:   return PROTO_ERR_PEER_OFFLINE;
    case ERR_INVALID_INVITE: return PROTO_ERR_INVALID_INVITE;
    case ERR_REGISTRATION_CLOSED: return PROTO_ERR_REGISTRATION_CLOSED;
    case ERR_ARCHIVED:       return PROTO_ERR_ARCHIVED;
    case ERR_ACCOUNT_DISABLED: return PROTO_ERR_ACCOUNT_DISABLED;
    case ERR_POSTING_RESTRICTED: return PROTO_ERR_POSTING_RESTRICTED;
    case ERR_INFO_BARRIER:   return PROTO_ERR_INFO_BARRIER;
    default:                 return PROTO_ERR_FORBIDDEN;
    }
}

static bool proto_error_is_known(uint8_t code) {
    return code >= (uint8_t)PROTO_ERR_NAME_TAKEN && code <= (uint8_t)PROTO_ERR_INFO_BARRIER;
}

static bool proto_call_end_is_known(uint8_t reason) {
    return reason <= (uint8_t)PROTO_CALL_END_DROPPED;
}

// --- Frames (24-byte fixed little-endian binary header, Part 7) -------------

ErrCode proto_frame_encode_header(const ProtoFrameHeader *hdr,
                                  uint8_t out_header[PROTO_FRAME_HEADER_BYTES]) {
    if (hdr == NULL || out_header == NULL || hdr->payload_len == 0) {
        return ERR_INVALID_ARG;
    }
    if (hdr->payload_len > CLACK_MAX_FRAME_SIZE) {
        return ERR_FRAME_TOO_LARGE;
    }
    if ((hdr->flags & ~(uint8_t)PROTO_FLAG_KNOWN_MASK) != 0 || hdr->reserved != 0) {
        return ERR_INVALID_ARG;
    }
    clack_write_u32_le(&out_header[0], hdr->payload_len);
    out_header[4] = hdr->opcode;
    out_header[5] = hdr->flags;
    clack_write_u16_le(&out_header[6], 0u);
    clack_write_u64_le(&out_header[8], hdr->channel_id);
    clack_write_u64_le(&out_header[16], hdr->message_id);
    return ERR_OK;
}

ErrCode proto_frame_decode_header(const uint8_t in_header[PROTO_FRAME_HEADER_BYTES],
                                  ProtoFrameHeader *out_hdr) {
    if (in_header == NULL || out_hdr == NULL) {
        return ERR_INVALID_ARG;
    }
    // Decode using explicit byte readers (never cast raw bytes to a struct).
    uint32_t declared = clack_read_u32_le(&in_header[0]);
    if (declared == 0) {
        return ERR_FRAME_EMPTY;
    }
    if (declared > CLACK_MAX_FRAME_SIZE) {
        return ERR_FRAME_TOO_LARGE;
    }
    uint8_t flags = in_header[5];
    uint16_t reserved = clack_read_u16_le(&in_header[6]);
    if ((flags & ~(uint8_t)PROTO_FLAG_KNOWN_MASK) != 0 || reserved != 0) {
        return ERR_MALFORMED_PACKET;
    }
    ProtoFrameHeader hdr = {0};
    hdr.payload_len = declared;
    hdr.opcode = in_header[4];
    hdr.flags = flags;
    hdr.reserved = 0;
    hdr.channel_id = clack_read_u64_le(&in_header[8]);
    hdr.message_id = clack_read_u64_le(&in_header[16]);
    *out_hdr = hdr;
    return ERR_OK;
}

ErrCode proto_frame_parse(ByteSlice buffer, ProtoFrameHeader *out_hdr, ByteSlice *out_payload,
                          size_t *out_consumed) {
    if (out_hdr == NULL || out_payload == NULL || out_consumed == NULL ||
        (buffer.ptr == NULL && buffer.len > 0)) {
        return ERR_INVALID_ARG;
    }
    *out_consumed = 0;
    if (buffer.len < PROTO_FRAME_HEADER_BYTES) {
        return ERR_OK;
    }
    // Validate payload_len <= CLACK_MAX_FRAME_SIZE before adding header size,
    // so malicious lengths can never wrap size_t arithmetic.
    ProtoFrameHeader hdr = {0};
    ErrCode err = proto_frame_decode_header(buffer.ptr, &hdr);
    if (err != ERR_OK) {
        return err;
    }
    size_t total = PROTO_FRAME_HEADER_BYTES + (size_t)hdr.payload_len;
    if (buffer.len < total) {
        return ERR_OK;
    }
    *out_hdr = hdr;
    *out_payload = bytes_make(&buffer.ptr[PROTO_FRAME_HEADER_BYTES], hdr.payload_len);
    *out_consumed = total;
    return ERR_OK;
}

ErrCode proto_ringbuf_read_frame(RingBuf *rb, ProtoFrameHeader *out_hdr, uint8_t *wrap_scratch,
                                 size_t scratch_cap, ByteSlice *out_payload, bool *out_ready) {
    if (rb == NULL || out_hdr == NULL || out_payload == NULL || out_ready == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_ready = false;
    size_t avail = ringbuf_readable(rb);
    if (avail < PROTO_FRAME_HEADER_BYTES) {
        return ERR_OK;
    }
    uint8_t raw[PROTO_FRAME_HEADER_BYTES];
    ringbuf_peek(rb, raw, PROTO_FRAME_HEADER_BYTES);
    ProtoFrameHeader hdr = {0};
    ErrCode err = proto_frame_decode_header(raw, &hdr);
    if (err != ERR_OK) {
        // Invalid header: never advance ring-buffer read pointer.
        return err;
    }
    // Safe addition: hdr.payload_len <= CLACK_MAX_FRAME_SIZE (65536).
    size_t total = PROTO_FRAME_HEADER_BYTES + (size_t)hdr.payload_len;
    if (avail < total) {
        return ERR_OK;
    }
    ringbuf_consume(rb, PROTO_FRAME_HEADER_BYTES);
    if (!ringbuf_take_slice(rb, hdr.payload_len, wrap_scratch, scratch_cap, out_payload)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_hdr = hdr;
    *out_ready = true;
    return ERR_OK;
}

ProtoFrameHeader proto_packet_frame_header(const Packet *packet, size_t wire_payload_len,
                                           uint8_t flags) {
    ProtoFrameHeader hdr = {0};
    hdr.payload_len = (uint32_t)wire_payload_len;
    hdr.opcode = (uint8_t)packet->type;
    hdr.flags = flags;
    switch (packet->type) {
    case PACKET_SEND_TEXT:
        hdr.channel_id = packet->data.send_text.channel_id;
        hdr.message_id = packet->data.send_text.client_nonce;
        break;
    case PACKET_SEND_E2EE:
        hdr.channel_id = packet->data.send_e2ee.channel_id;
        hdr.message_id = packet->data.send_e2ee.client_nonce;
        hdr.flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    case PACKET_SEND_ATTACHMENT:
        hdr.channel_id = packet->data.send_attachment.channel_id;
        break;
    case PACKET_MESSAGE:
        hdr.channel_id = packet->data.message.channel_id;
        hdr.message_id = packet->data.message.message_id;
        break;
    case PACKET_E2EE_MESSAGE:
        hdr.channel_id = packet->data.e2ee_message.channel_id;
        hdr.message_id = packet->data.e2ee_message.message_id;
        hdr.flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    case PACKET_MESSAGE_ACK:
        hdr.channel_id = packet->data.message_ack.channel_id;
        hdr.message_id = packet->data.message_ack.message_id;
        break;
    case PACKET_SYNC:
        hdr.channel_id = packet->data.sync.channel_id;
        hdr.message_id = packet->data.sync.after_id;
        break;
    case PACKET_SYNC_DONE:
        hdr.channel_id = packet->data.sync_done.channel_id;
        hdr.message_id = packet->data.sync_done.up_to_id;
        break;
    case PACKET_CHANNEL:
        hdr.channel_id = packet->data.channel.channel_id;
        break;
    case PACKET_MEMBER:
        hdr.channel_id = packet->data.member.channel_id;
        break;
    case PACKET_INVITE:
        hdr.channel_id = packet->data.invite.channel_id;
        break;
    case PACKET_REACT:
        hdr.channel_id = packet->data.react.channel_id;
        hdr.message_id = packet->data.react.message_id;
        break;
    case PACKET_REACTION:
        hdr.channel_id = packet->data.reaction.channel_id;
        hdr.message_id = packet->data.reaction.message_id;
        break;
    case PACKET_ERROR:
        hdr.channel_id = packet->data.error.channel_id;
        break;
    case PACKET_CALL_START:
        hdr.channel_id = packet->data.call_start.channel_id;
        break;
    case PACKET_CALL_RING:
        hdr.channel_id = packet->data.call_ring.channel_id;
        break;
    case PACKET_LEAVE_CHANNEL:
        hdr.channel_id = packet->data.leave_channel.channel_id;
        break;
    case PACKET_KICK:
        hdr.channel_id = packet->data.kick.channel_id;
        break;
    case PACKET_SEND_SENDER_KEY:
        hdr.channel_id = packet->data.send_sender_key.channel_id;
        hdr.flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    case PACKET_MEMBER_LEFT:
        hdr.channel_id = packet->data.member_left.channel_id;
        break;
    case PACKET_SENDER_KEY:
        hdr.channel_id = packet->data.sender_key.channel_id;
        hdr.flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    case PACKET_PIN_SET:
        hdr.channel_id = packet->data.pin_set.channel_id;
        hdr.message_id = packet->data.pin_set.message_id;
        break;
    case PACKET_PIN_UPDATE:
        hdr.channel_id = packet->data.pin_update.channel_id;
        hdr.message_id = packet->data.pin_update.message_id;
        break;
    case PACKET_TYPING:
        // Ephemeral: relays must never persist it (v13).
        hdr.channel_id = packet->data.typing.channel_id;
        hdr.flags |= (uint8_t)PROTO_FLAG_EPHEMERAL;
        break;
    case PACKET_READ_CURSOR:
        hdr.channel_id = packet->data.read_cursor.channel_id;
        hdr.message_id = packet->data.read_cursor.last_read_message_id;
        break;
    case PACKET_SCHEDULED_CREATE:
        hdr.channel_id = packet->data.scheduled_create.channel_id;
        hdr.flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    case PACKET_SCHEDULED_CANCEL:
        hdr.message_id = packet->data.scheduled_cancel.scheduled_id;
        break;
    case PACKET_SCHEDULED_ITEM:
        hdr.channel_id = packet->data.scheduled_item.channel_id;
        hdr.message_id = packet->data.scheduled_item.scheduled_id;
        break;
    case PACKET_BOOKMARK_SYNC:
        hdr.message_id = packet->data.bookmark_sync.version;
        hdr.flags |= (uint8_t)PROTO_FLAG_E2EE;
        break;
    case PACKET_SET_PRESENCE:
    case PACKET_USER_GROUP_SET:
    case PACKET_USER_GROUP:
    case PACKET_CHANGE_PASSWORD:
    case PACKET_DELETE_ACCOUNT:
    case PACKET_TOTP:
    case PACKET_TOTP_VERIFY:
    case PACKET_KEY_BACKUP:
    case PACKET_DEVICE_LINK:
        proto_v14_frame_header(packet, &hdr);
        break;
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
        proto_v15_frame_header(packet, &hdr);
        break;
    case PACKET_BACKFILL_ALL:
        hdr.channel_id = packet->data.backfill_all.cursor_channel_id;
        hdr.message_id = packet->data.backfill_all.cursor_after_id;
        break;
    case PACKET_BACKFILL_DONE:
        hdr.channel_id = packet->data.backfill_done.next_channel_id;
        hdr.message_id = packet->data.backfill_done.next_after_id;
        break;
    case PACKET_HUDDLE_START:
    case PACKET_HUDDLE_JOIN:
    case PACKET_HUDDLE_LEAVE:
    case PACKET_HUDDLE_STATE:
    case PACKET_HUDDLE_KEY:
    case PACKET_HUDDLE_PARTICIPANTS:
        proto_v17_frame_header(packet, &hdr);
        break;
    case PACKET_ADMIN:
    case PACKET_REPORT_MESSAGE:
    case PACKET_ADMIN_RESULT:
    case PACKET_ADMIN_USER:
    case PACKET_ADMIN_AUDIT:
    case PACKET_ADMIN_REPORT:
    case PACKET_ADMIN_STATS:
    case PACKET_ADMIN_LIST_DONE:
    case PACKET_MODERATION:
        proto_v19_frame_header(packet, &hdr);
        break;
    case PACKET_SCHEDULED_LIST:
    case PACKET_SCHEDULED_LIST_DONE:
    case PACKET_AUTH:
    case PACKET_CREATE_CHANNEL:
    case PACKET_BLOB_PUT:
    case PACKET_BLOB_CHUNK:
    case PACKET_BLOB_GET:
    case PACKET_EMOTE_ADD:
    case PACKET_SET_PROFILE:
    case PACKET_SET_AVATAR:
    case PACKET_SIGN_OUT:
    case PACKET_OPEN_DM:
    case PACKET_CALL_ACCEPT:
    case PACKET_CALL_HANGUP:
    case PACKET_CALL_MEDIA_STATE:
    case PACKET_WELCOME:
    case PACKET_USER:
    case PACKET_BLOB_PUT_READY:
    case PACKET_BLOB_PUT_DONE:
    case PACKET_BLOB_DATA:
    case PACKET_BLOB_ERROR:
    case PACKET_EMOTE:
    case PACKET_PROFILE:
    case PACKET_CALL_ANSWERED:
    case PACKET_CALL_ENDED:
    case PACKET_CALL_STATE:
    case PACKET_PUBLISH_IDENTITY:
    case PACKET_IDENTITY_KEY:
    case PACKET_INVITE_LINK_CREATE:
    case PACKET_INVITE_LINK_REVOKE:
    case PACKET_INVITE_LINK_LIST:
    case PACKET_WORKSPACE_INFO:
    case PACKET_INVITE_LINK:
    case PACKET_INVITE_LINK_LIST_DONE:
        break;
    }
    return hdr;
}

// --- Handshake --------------------------------------------------------------

ErrCode proto_hello_encode(const ProtoHello *hello, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (hello == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t len = hello->has_identity ? PROTO_HUB_HELLO_BYTES : PROTO_HELLO_BYTES;
    if (out_cap < len) {
        return ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out, PROTO_MAGIC, sizeof(PROTO_MAGIC));
    out[4] = (uint8_t)PROTO_VERSION;
    memcpy(&out[5], hello->key, PROTO_KEY_BYTES);
    if (hello->has_identity) {
        memcpy(&out[PROTO_HELLO_BYTES], hello->identity, PROTO_IDENTITY_BYTES);
        memcpy(&out[PROTO_HELLO_BYTES + PROTO_IDENTITY_BYTES], hello->signature, PROTO_SIGNATURE_BYTES);
    }
    *out_len = len;
    return ERR_OK;
}

ErrCode proto_hello_decode(ByteSlice payload, ProtoHello *out_hello) {
    if (out_hello == NULL || payload.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    // Check the magic and version first, so an old peer gets a clear
    // "unsupported version" even though its hello has another length.
    if (payload.len < PROTO_HELLO_BYTES || memcmp(payload.ptr, PROTO_MAGIC, sizeof(PROTO_MAGIC)) != 0) {
        return ERR_MALFORMED_PACKET;
    }
    if (payload.ptr[4] != PROTO_VERSION) {
        return ERR_UNSUPPORTED_VERSION;
    }
    if (payload.len != PROTO_HELLO_BYTES && payload.len != PROTO_HUB_HELLO_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    ProtoHello hello = {0};
    memcpy(hello.key, &payload.ptr[5], PROTO_KEY_BYTES);
    hello.has_identity = (payload.len == PROTO_HUB_HELLO_BYTES);
    if (hello.has_identity) {
        memcpy(hello.identity, &payload.ptr[PROTO_HELLO_BYTES], PROTO_IDENTITY_BYTES);
        memcpy(hello.signature, &payload.ptr[PROTO_HELLO_BYTES + PROTO_IDENTITY_BYTES], PROTO_SIGNATURE_BYTES);
    }
    *out_hello = hello;
    return ERR_OK;
}

// --- Packets: writer --------------------------------------------------------

static uint8_t *writer_claim(Writer *w, size_t count) {
    if (w->has_overflowed || count > w->cap - w->pos) {
        w->has_overflowed = true;
        return NULL;
    }
    uint8_t *slot = &w->out[w->pos];
    w->pos += count;
    return slot;
}

void writer_u8(Writer *w, uint8_t value) {
    uint8_t *slot = writer_claim(w, 1);
    if (slot != NULL) {
        slot[0] = value;
    }
}

void writer_u16(Writer *w, uint16_t value) {
    uint8_t *slot = writer_claim(w, 2);
    if (slot != NULL) {
        be_put_u16(slot, value);
    }
}

void writer_u32(Writer *w, uint32_t value) {
    uint8_t *slot = writer_claim(w, 4);
    if (slot != NULL) {
        be_put_u32(slot, value);
    }
}

void writer_u64(Writer *w, uint64_t value) {
    uint8_t *slot = writer_claim(w, 8);
    if (slot != NULL) {
        be_put_u64(slot, value);
    }
}

void writer_bytes(Writer *w, const void *data, size_t len) {
    uint8_t *slot = writer_claim(w, len);
    if (slot != NULL && len > 0) {
        memcpy(slot, data, len);
    }
}

// Names are length-prefixed with one byte (callers validated len <= 32).
void writer_name(Writer *w, StrSlice name) {
    writer_u8(w, (uint8_t)name.len);
    writer_bytes(w, name.ptr, name.len);
}

// Short text (profile fields, passwords): u8 length; the caller validated it.
void writer_short_text(Writer *w, StrSlice text) {
    writer_u8(w, (uint8_t)text.len);
    writer_bytes(w, text.ptr, text.len);
}

static void writer_avatar_ref(Writer *w, const AvatarRef *ref) {
    writer_bytes(w, ref->sha256, PROTO_SHA256_BYTES);
    writer_u64(w, ref->size);
}

static void writer_token(Writer *w, bool has_token, const uint8_t token[PROTO_TOKEN_BYTES]) {
    writer_u8(w, has_token ? 1u : 0u);
    if (has_token) {
        writer_bytes(w, token, PROTO_TOKEN_BYTES);
    }
}

// Text whose length the caller validated (<= PROTO_MAX_TEXT_BYTES); may be empty.
static void writer_text(Writer *w, StrSlice text) {
    writer_u16(w, (uint16_t)text.len);
    writer_bytes(w, text.ptr, text.len);
}

static void writer_attachment(Writer *w, const Attachment *att) {
    writer_bytes(w, att->sha256, PROTO_SHA256_BYTES);
    writer_u64(w, att->size);
    writer_u8(w, (uint8_t)att->kind);
    writer_u16(w, att->width);
    writer_u16(w, att->height);
    writer_u32(w, att->duration_ms);
    writer_name(w, attachment_name(att));
}

// Chunk payload whose length the caller validated (1..PROTO_BLOB_CHUNK_BYTES).
static void writer_chunk(Writer *w, ByteSlice data) {
    writer_u16(w, (uint16_t)data.len);
    writer_bytes(w, data.ptr, data.len);
}

// --- Packets: encoding ------------------------------------------------------

static bool proto_chunk_is_valid(ByteSlice data, uint64_t offset, uint64_t total) {
    if (data.ptr == NULL || data.len == 0 || data.len > PROTO_BLOB_CHUNK_BYTES) {
        return false;
    }
    return total >= 1 && total <= ATTACH_MAX_BYTES && offset < total && data.len <= total - offset;
}

static bool proto_message_is_encodable(const Packet *p) {
    bool has_ids = p->data.message.message_id != 0 && p->data.message.channel_id != 0 &&
                   p->data.message.author_id != 0;
    if (!has_ids) {
        return false;
    }
    if (p->data.message.has_attachment) {
        return attachment_is_valid(&p->data.message.attachment) &&
               proto_caption_is_valid(p->data.message.text);
    }
    return proto_text_is_valid(p->data.message.text);
}

static bool proto_blob_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_BLOB_PUT:
        return p->data.blob_put.size >= 1 && p->data.blob_put.size <= ATTACH_MAX_BYTES &&
               p->data.blob_put.resume_offset < p->data.blob_put.size;
    case PACKET_BLOB_PUT_READY:
        return p->data.blob_put_ready.need_data || p->data.blob_put_ready.resume_offset == 0;
    case PACKET_BLOB_CHUNK:
        return proto_chunk_is_valid(p->data.blob_chunk.data, p->data.blob_chunk.offset,
                                    ATTACH_MAX_BYTES);
    case PACKET_BLOB_DATA:
        return proto_chunk_is_valid(p->data.blob_data.data, p->data.blob_data.offset,
                                    p->data.blob_data.total);
    case PACKET_BLOB_ERROR:
        return proto_error_is_known((uint8_t)p->data.blob_error.code);
    default:
        return true;  // GET, PUT_DONE: a digest is always well-formed.
    }
}

static bool proto_extra_blobs_are_valid(bool has_blob, uint8_t count, const uint64_t *sizes) {
    if (!has_blob) {
        return count == 0;
    }
    if (count >= ATTACH_MAX_PER_MESSAGE) {
        return false;
    }
    for (uint8_t i = 0; i < count; i++) {
        if (sizes[i] < 1 || sizes[i] > ATTACH_MAX_BYTES) {
            return false;
        }
    }
    return true;
}

static bool proto_emoji_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_REACT:
        return p->data.react.channel_id != 0 && p->data.react.message_id != 0 &&
               emoji_name_is_valid(p->data.react.name);
    case PACKET_EMOTE_ADD:
        return emote_name_is_valid(p->data.emote_add.name) && p->data.emote_add.size >= 1 &&
               p->data.emote_add.size <= EMOTE_MAX_BYTES;
    case PACKET_EMOTE:
        return p->data.emote.emote_id != 0 && p->data.emote.creator_id != 0 &&
               emote_name_is_valid(p->data.emote.name) && p->data.emote.size >= 1 &&
               p->data.emote.size <= EMOTE_MAX_BYTES;
    case PACKET_REACTION:
        return p->data.reaction.channel_id != 0 && p->data.reaction.message_id != 0 &&
               p->data.reaction.user_id != 0 && p->data.reaction.seq != 0 &&
               emoji_name_is_valid(p->data.reaction.name);
    default:
        return false;
    }
}

static bool proto_auth_is_encodable(const Packet *p) {
    if (!proto_user_name_is_valid(p->data.auth.name)) {
        return false;
    }
    switch (p->data.auth.method) {
    case PROTO_AUTH_TOKEN:
        return p->data.auth.purpose == PROTO_AUTH_CHAT || p->data.auth.purpose == PROTO_AUTH_DATA;
    case PROTO_AUTH_LOGIN:
        return p->data.auth.purpose == PROTO_AUTH_CHAT && password_is_valid(p->data.auth.password);
    case PROTO_AUTH_REGISTER:
        return p->data.auth.purpose == PROTO_AUTH_CHAT && password_is_valid(p->data.auth.password) &&
               (!p->data.auth.has_invite ||
                reset_code_is_valid(str_make(p->data.auth.invite_code, PROTO_INVITE_CODE_CHARS)));
    case PROTO_AUTH_RESET:
        return p->data.auth.purpose == PROTO_AUTH_CHAT && password_is_valid(p->data.auth.password) &&
               reset_code_is_valid(str_make(p->data.auth.reset_code, RESET_CODE_CHARS));
    case PROTO_AUTH_SSO:
        return proto_v19_sso_auth_is_valid(p);
    }
    return false;
}

static bool proto_profile_texts_are_valid(StrSlice display_name, StrSlice status, StrSlice bio) {
    return profile_display_name_is_valid(display_name) && profile_status_is_valid(status) &&
           profile_bio_is_valid(bio);
}

static bool proto_profile_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_SET_PROFILE:
        return proto_profile_texts_are_valid(p->data.set_profile.display_name, p->data.set_profile.status,
                                             p->data.set_profile.bio) &&
               profile_extras_is_valid(&p->data.set_profile.extras);
    case PACKET_SET_AVATAR:
        return !p->data.set_avatar.has_avatar ||
               (p->data.set_avatar.size >= 1 && p->data.set_avatar.size <= AVATAR_MAX_SOURCE_BYTES);
    case PACKET_SIGN_OUT:
        return true;
    case PACKET_PROFILE:
        return p->data.profile.user_id != 0 && p->data.profile.revision != 0 &&
               proto_profile_texts_are_valid(p->data.profile.display_name, p->data.profile.status,
                                             p->data.profile.bio) &&
               avatar_pair_is_valid(&p->data.profile.avatar) &&
               profile_extras_is_valid(&p->data.profile.extras);
    default:
        return false;
    }
}

// A named channel carries a valid name; a DM carries its two users, lower
// id first (one canonical form, so the same pair always encodes alike).
static bool proto_channel_is_encodable(const Packet *p) {
    if (p->data.channel.channel_id == 0 || !proto_v15_channel_tail_is_valid(p) ||
        !proto_v19_channel_tail_is_valid(p)) {
        return false;
    }
    switch (p->data.channel.kind) {
    case PROTO_CHANNEL_NAMED: return proto_channel_name_is_valid(p->data.channel.name);
    case PROTO_CHANNEL_DM: {
        const uint64_t *ids = p->data.channel.dm_user_ids;
        return ids[0] != 0 && ids[0] <= ids[1];
    }
    case PROTO_CHANNEL_GROUP_DM: return p->data.channel.name.len == 0;
    }
    return false;
}

static bool proto_call_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_CALL_START:
        return p->data.call_start.channel_id != 0;
    case PACKET_CALL_ACCEPT:
        return p->data.call_accept.call_id != 0;
    case PACKET_CALL_HANGUP:
        return p->data.call_hangup.call_id != 0 &&
               proto_call_end_is_known((uint8_t)p->data.call_hangup.reason);
    case PACKET_CALL_MEDIA_STATE:
        return p->data.call_media_state.call_id != 0;
    case PACKET_CALL_RING:
        return p->data.call_ring.call_id != 0 && p->data.call_ring.channel_id != 0 &&
               p->data.call_ring.caller_id != 0;
    case PACKET_CALL_ANSWERED:
        return p->data.call_answered.call_id != 0 && p->data.call_answered.callee_id != 0;
    case PACKET_CALL_ENDED:
        return p->data.call_ended.call_id != 0 &&
               proto_call_end_is_known((uint8_t)p->data.call_ended.reason);
    case PACKET_CALL_STATE:
        return p->data.call_state.call_id != 0 && p->data.call_state.user_id != 0;
    default:
        return false;
    }
}

static bool proto_sender_key_ct_is_valid(ByteSlice ct) {
    return ct.ptr != NULL && ct.len >= 1 && ct.len <= PROTO_MAX_SENDER_KEY_BYTES;
}

// Part 10 membership and Sender Key packets.
static bool proto_membership_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_LEAVE_CHANNEL: return p->data.leave_channel.channel_id != 0;
    case PACKET_KICK:          return p->data.kick.channel_id != 0 && p->data.kick.user_id != 0;
    case PACKET_SEND_SENDER_KEY:
        return p->data.send_sender_key.channel_id != 0 && p->data.send_sender_key.recipient_id != 0 &&
               p->data.send_sender_key.epoch != 0 &&
               proto_sender_key_ct_is_valid(p->data.send_sender_key.ciphertext);
    case PACKET_MEMBER_LEFT:
        return p->data.member_left.channel_id != 0 && p->data.member_left.user_id != 0;
    case PACKET_SENDER_KEY:
        return p->data.sender_key.channel_id != 0 && p->data.sender_key.sender_id != 0 &&
               p->data.sender_key.epoch != 0 && proto_sender_key_ct_is_valid(p->data.sender_key.ciphertext);
    default:
        return false;
    }
}

static bool proto_e2ee_meta_is_valid(ProtoMsgKind kind, uint64_t parent_id, uint64_t target_id,
                                     bool broadcast, bool has_blob) {
    switch (kind) {
    case PROTO_MSG_POST:
        return target_id == 0 && (!broadcast || parent_id != 0);
    case PROTO_MSG_EDIT:
    case PROTO_MSG_DELETE:
        return target_id != 0 && parent_id == 0 && !broadcast && !has_blob;
    }
    return false;
}

static bool proto_msg_kind_is_known(uint8_t raw) {
    return raw == (uint8_t)PROTO_MSG_POST || raw == (uint8_t)PROTO_MSG_EDIT ||
           raw == (uint8_t)PROTO_MSG_DELETE;
}

static bool proto_registration_is_known(uint8_t raw) {
    return raw <= (uint8_t)PROTO_REGISTRATION_CLOSED;
}

static bool proto_invite_limits_are_valid(uint64_t expires_in_ms, uint32_t max_uses) {
    return expires_in_ms <= PROTO_MAX_INVITE_TTL_MS && max_uses <= PROTO_MAX_INVITE_USES;
}

// Part 13 (v12) workspace and invite packets.
static bool proto_workspace_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_INVITE_LINK_CREATE:
        return proto_invite_limits_are_valid(p->data.invite_link_create.expires_in_ms,
                                             p->data.invite_link_create.max_uses);
    case PACKET_INVITE_LINK_REVOKE:
        return p->data.invite_link_revoke.invite_id != 0;
    case PACKET_INVITE_LINK_LIST:
    case PACKET_INVITE_LINK_LIST_DONE:
        return true;
    case PACKET_WORKSPACE_INFO:
        return proto_workspace_name_is_valid(p->data.workspace_info.name) &&
               proto_server_version_is_valid(p->data.workspace_info.server_version) &&
               proto_registration_is_known((uint8_t)p->data.workspace_info.registration) &&
               (!p->data.workspace_info.has_icon || (p->data.workspace_info.icon_size >= 1 &&
                                                     p->data.workspace_info.icon_size <= AVATAR_MAX_SOURCE_BYTES)) &&
               proto_profile_field_labels_are_valid(p->data.workspace_info.profile_field_count,
                                                    p->data.workspace_info.profile_fields) &&
               proto_v19_workspace_tail_is_valid(p);
    case PACKET_INVITE_LINK:
        return p->data.invite_link.invite_id != 0 && p->data.invite_link.max_uses <= PROTO_MAX_INVITE_USES &&
               p->data.invite_link.created_at_ms >= 0 && p->data.invite_link.expires_at_ms >= 0 &&
               (!p->data.invite_link.has_code ||
                reset_code_is_valid(str_make(p->data.invite_link.code, PROTO_INVITE_CODE_CHARS)));
    default:
        return false;
    }
}

static bool proto_sched_status_is_known(uint8_t raw) {
    return raw <= (uint8_t)PROTO_SCHED_CANCELLED;
}

// Part 14A/B (v13) productivity packets. TYPING, READ_CURSOR, and BOOKMARK_SYNC
// travel both ways.
static bool proto_productivity_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_PIN_SET:
        return p->data.pin_set.channel_id != 0 && p->data.pin_set.message_id != 0;
    case PACKET_PIN_UPDATE:
        return p->data.pin_update.channel_id != 0 && p->data.pin_update.message_id != 0 &&
               p->data.pin_update.pinned_by != 0 && p->data.pin_update.pinned_at_ms >= 0;
    case PACKET_TYPING:
        return p->data.typing.channel_id != 0;
    case PACKET_READ_CURSOR:
        return p->data.read_cursor.channel_id != 0 && p->data.read_cursor.read_at_ms >= 0;
    case PACKET_SCHEDULED_CREATE:
        return p->data.scheduled_create.channel_id != 0 &&
               p->data.scheduled_create.deliver_at_ms > 0 &&
               (!p->data.scheduled_create.broadcast_to_channel ||
                p->data.scheduled_create.parent_id != 0) &&
               p->data.scheduled_create.ciphertext.ptr != NULL &&
               p->data.scheduled_create.ciphertext.len >= 1 &&
               p->data.scheduled_create.ciphertext.len <= PROTO_MAX_E2EE_BYTES &&
               (!p->data.scheduled_create.has_blob ||
                (p->data.scheduled_create.blob_size >= 1 &&
                 p->data.scheduled_create.blob_size <= ATTACH_MAX_BYTES));
    case PACKET_SCHEDULED_CANCEL:
        return p->data.scheduled_cancel.scheduled_id != 0;
    case PACKET_SCHEDULED_LIST:
    case PACKET_SCHEDULED_LIST_DONE:
        return true;
    case PACKET_SCHEDULED_ITEM:
        return p->data.scheduled_item.scheduled_id != 0 &&
               p->data.scheduled_item.channel_id != 0 &&
               p->data.scheduled_item.deliver_at_ms > 0 &&
               p->data.scheduled_item.created_at_ms >= 0 &&
               proto_sched_status_is_known((uint8_t)p->data.scheduled_item.status);
    case PACKET_BOOKMARK_SYNC:
        return p->data.bookmark_sync.version >= 1 &&
               (!p->data.bookmark_sync.is_from_server ||
                p->data.bookmark_sync.updated_at_ms >= 0) &&
               p->data.bookmark_sync.blob.ptr != NULL &&
               p->data.bookmark_sync.blob.len >= 1 &&
               p->data.bookmark_sync.blob.len <= PROTO_MAX_BOOKMARK_BLOB_BYTES;
    default:
        return false;
    }
}

// Checks the semantic rules (valid names, non-zero ids, text bounds) before
// anything is written, so we never emit a packet our own decoder would reject.
static bool proto_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_AUTH:           return proto_auth_is_encodable(p);
    case PACKET_SET_PROFILE:
    case PACKET_SET_AVATAR:
    case PACKET_SIGN_OUT:
    case PACKET_PROFILE:
        return proto_profile_packet_is_encodable(p);
    case PACKET_CREATE_CHANNEL:
        return proto_channel_name_is_valid(p->data.create_channel.name) &&
               proto_visibility_is_known((uint32_t)p->data.create_channel.visibility);
    case PACKET_INVITE:
        return p->data.invite.channel_id != 0 && proto_user_name_is_valid(p->data.invite.user_name);
    case PACKET_SEND_TEXT:
        return p->data.send_text.channel_id != 0 && proto_text_is_valid(p->data.send_text.text);
    case PACKET_SYNC:           return p->data.sync.channel_id != 0;
    case PACKET_WELCOME:        return p->data.welcome.user_id != 0;
    case PACKET_USER:
        return p->data.user.user_id != 0 && p->data.user.global_id != 0 &&
               proto_user_packet_name_is_valid(p->data.user.is_remote, p->data.user.name) &&
               (uint32_t)p->data.user.presence <= (uint32_t)PROTO_PRESENCE_DND &&
               proto_role_is_known((uint32_t)p->data.user.role);
    case PACKET_CHANNEL:        return proto_channel_is_encodable(p);
    case PACKET_OPEN_DM:        return p->data.open_dm.user_id != 0;
    case PACKET_MEMBER:
        return p->data.member.channel_id != 0 && p->data.member.user_id != 0;
    case PACKET_MESSAGE:        return proto_message_is_encodable(p);
    case PACKET_SYNC_DONE:      return p->data.sync_done.channel_id != 0;
    case PACKET_ERROR:          return proto_error_is_known((uint8_t)p->data.error.code);
    case PACKET_SEND_ATTACHMENT:
        return p->data.send_attachment.channel_id != 0 &&
               attachment_is_valid(&p->data.send_attachment.attachment) &&
               proto_caption_is_valid(p->data.send_attachment.text);
    case PACKET_BLOB_PUT:
    case PACKET_BLOB_CHUNK:
    case PACKET_BLOB_GET:
    case PACKET_BLOB_PUT_READY:
    case PACKET_BLOB_PUT_DONE:
    case PACKET_BLOB_DATA:
    case PACKET_BLOB_ERROR:
        return proto_blob_packet_is_encodable(p);
    case PACKET_REACT:
    case PACKET_EMOTE_ADD:
    case PACKET_EMOTE:
    case PACKET_REACTION:
        return proto_emoji_packet_is_encodable(p);
    case PACKET_CALL_START:
    case PACKET_CALL_ACCEPT:
    case PACKET_CALL_HANGUP:
    case PACKET_CALL_MEDIA_STATE:
    case PACKET_CALL_RING:
    case PACKET_CALL_ANSWERED:
    case PACKET_CALL_ENDED:
    case PACKET_CALL_STATE:
        return proto_call_packet_is_encodable(p);
    case PACKET_MESSAGE_ACK:
        return p->data.message_ack.channel_id != 0 && p->data.message_ack.client_nonce != 0 &&
               p->data.message_ack.message_id != 0;
    case PACKET_PUBLISH_IDENTITY:
        return true;
    case PACKET_IDENTITY_KEY:
        return p->data.identity_key.user_id != 0;
    case PACKET_SEND_E2EE:
        return p->data.send_e2ee.channel_id != 0 &&
               proto_e2ee_meta_is_valid(p->data.send_e2ee.msg_kind, p->data.send_e2ee.parent_id,
                                        p->data.send_e2ee.target_message_id,
                                        p->data.send_e2ee.broadcast_to_channel,
                                        p->data.send_e2ee.has_blob) &&
               p->data.send_e2ee.ciphertext.ptr != NULL &&
               p->data.send_e2ee.ciphertext.len >= 1 &&
               p->data.send_e2ee.ciphertext.len <= PROTO_MAX_E2EE_BYTES &&
               (!p->data.send_e2ee.has_blob ||
                (p->data.send_e2ee.blob_size >= 1 && p->data.send_e2ee.blob_size <= ATTACH_MAX_BYTES)) &&
               proto_extra_blobs_are_valid(p->data.send_e2ee.has_blob,
                                           p->data.send_e2ee.extra_blob_count,
                                           p->data.send_e2ee.extra_blob_size);
    case PACKET_E2EE_MESSAGE:
        return p->data.e2ee_message.message_id != 0 && p->data.e2ee_message.channel_id != 0 &&
               p->data.e2ee_message.author_id != 0 &&
               proto_e2ee_meta_is_valid(p->data.e2ee_message.msg_kind, p->data.e2ee_message.parent_id,
                                        p->data.e2ee_message.target_message_id,
                                        p->data.e2ee_message.broadcast_to_channel,
                                        p->data.e2ee_message.has_blob) &&
               p->data.e2ee_message.ciphertext.ptr != NULL &&
               p->data.e2ee_message.ciphertext.len >= 1 &&
               p->data.e2ee_message.ciphertext.len <= PROTO_MAX_E2EE_BYTES &&
               (!p->data.e2ee_message.has_blob ||
                (p->data.e2ee_message.blob_size >= 1 &&
                 p->data.e2ee_message.blob_size <= ATTACH_MAX_BYTES)) &&
               proto_extra_blobs_are_valid(p->data.e2ee_message.has_blob,
                                           p->data.e2ee_message.extra_blob_count,
                                           p->data.e2ee_message.extra_blob_size);
    case PACKET_LEAVE_CHANNEL:
    case PACKET_KICK:
    case PACKET_SEND_SENDER_KEY:
    case PACKET_MEMBER_LEFT:
    case PACKET_SENDER_KEY:
        return proto_membership_packet_is_encodable(p);
    case PACKET_INVITE_LINK_CREATE:
    case PACKET_INVITE_LINK_REVOKE:
    case PACKET_INVITE_LINK_LIST:
    case PACKET_WORKSPACE_INFO:
    case PACKET_INVITE_LINK:
    case PACKET_INVITE_LINK_LIST_DONE:
        return proto_workspace_packet_is_encodable(p);
    case PACKET_PIN_SET:
    case PACKET_PIN_UPDATE:
    case PACKET_TYPING:
    case PACKET_READ_CURSOR:
    case PACKET_SCHEDULED_CREATE:
    case PACKET_SCHEDULED_CANCEL:
    case PACKET_SCHEDULED_LIST:
    case PACKET_SCHEDULED_ITEM:
    case PACKET_SCHEDULED_LIST_DONE:
    case PACKET_BOOKMARK_SYNC:
        return proto_productivity_packet_is_encodable(p);
    case PACKET_SET_PRESENCE:
    case PACKET_USER_GROUP_SET:
    case PACKET_USER_GROUP:
    case PACKET_CHANGE_PASSWORD:
    case PACKET_DELETE_ACCOUNT:
    case PACKET_TOTP:
    case PACKET_TOTP_VERIFY:
    case PACKET_KEY_BACKUP:
    case PACKET_DEVICE_LINK:
        return proto_v14_is_encodable(p);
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
        return proto_v15_is_encodable(p);
    case PACKET_BACKFILL_ALL:
        return p->data.backfill_all.max_messages >= 1 &&
               p->data.backfill_all.max_messages <= PROTO_BACKFILL_MAX_MESSAGES;
    case PACKET_BACKFILL_DONE:
        return p->data.backfill_done.channels_done <= p->data.backfill_done.total_channels &&
               (p->data.backfill_done.has_more ||
                (p->data.backfill_done.next_channel_id == 0 && p->data.backfill_done.next_after_id == 0));
    case PACKET_HUDDLE_START:
    case PACKET_HUDDLE_JOIN:
    case PACKET_HUDDLE_LEAVE:
    case PACKET_HUDDLE_STATE:
    case PACKET_HUDDLE_KEY:
    case PACKET_HUDDLE_PARTICIPANTS:
        return proto_v17_is_encodable(p);
    case PACKET_ADMIN:
    case PACKET_REPORT_MESSAGE:
    case PACKET_ADMIN_RESULT:
    case PACKET_ADMIN_USER:
    case PACKET_ADMIN_AUDIT:
    case PACKET_ADMIN_REPORT:
    case PACKET_ADMIN_STATS:
    case PACKET_ADMIN_LIST_DONE:
    case PACKET_MODERATION:
        return proto_v19_is_encodable(p);
    }
    return false;
}

// Blob packets, split out to keep proto_write_body short.
static void proto_write_blob_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_BLOB_PUT:
        writer_bytes(w, p->data.blob_put.sha256, PROTO_SHA256_BYTES);
        writer_u64(w, p->data.blob_put.size);
        writer_u64(w, p->data.blob_put.resume_offset);
        break;
    case PACKET_BLOB_CHUNK:
        writer_bytes(w, p->data.blob_chunk.sha256, PROTO_SHA256_BYTES);
        writer_u64(w, p->data.blob_chunk.offset);
        writer_chunk(w, p->data.blob_chunk.data);
        break;
    case PACKET_BLOB_GET:
        writer_bytes(w, p->data.blob_get.sha256, PROTO_SHA256_BYTES);
        break;
    case PACKET_BLOB_PUT_READY:
        writer_bytes(w, p->data.blob_put_ready.sha256, PROTO_SHA256_BYTES);
        writer_u8(w, p->data.blob_put_ready.need_data ? 1u : 0u);
        writer_u64(w, p->data.blob_put_ready.resume_offset);
        writer_u64(w, p->data.blob_put_ready.quota_used_bytes);
        writer_u64(w, p->data.blob_put_ready.quota_limit_bytes);
        break;
    case PACKET_BLOB_PUT_DONE:
        writer_bytes(w, p->data.blob_put_done.sha256, PROTO_SHA256_BYTES);
        break;
    case PACKET_BLOB_DATA:
        writer_bytes(w, p->data.blob_data.sha256, PROTO_SHA256_BYTES);
        writer_u64(w, p->data.blob_data.total);
        writer_u64(w, p->data.blob_data.offset);
        writer_chunk(w, p->data.blob_data.data);
        break;
    case PACKET_BLOB_ERROR:
        writer_bytes(w, p->data.blob_error.sha256, PROTO_SHA256_BYTES);
        writer_u8(w, (uint8_t)p->data.blob_error.code);
        break;
    default:
        break;
    }
}

// Reactions and emotes, split out to keep proto_write_body short.
static void proto_write_emoji_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_REACT:
        writer_u64(w, p->data.react.channel_id);
        writer_u64(w, p->data.react.message_id);
        writer_name(w, p->data.react.name);
        writer_u8(w, p->data.react.is_add ? 1u : 0u);
        break;
    case PACKET_EMOTE_ADD:
        writer_name(w, p->data.emote_add.name);
        writer_bytes(w, p->data.emote_add.sha256, PROTO_SHA256_BYTES);
        writer_u64(w, p->data.emote_add.size);
        break;
    case PACKET_EMOTE:
        writer_u64(w, p->data.emote.emote_id);
        writer_u64(w, p->data.emote.creator_id);
        writer_name(w, p->data.emote.name);
        writer_bytes(w, p->data.emote.sha256, PROTO_SHA256_BYTES);
        writer_u64(w, p->data.emote.size);
        writer_u8(w, p->data.emote.is_deleted ? 1u : 0u);  // v19.
        break;
    case PACKET_REACTION:
        writer_u64(w, p->data.reaction.channel_id);
        writer_u64(w, p->data.reaction.message_id);
        writer_u64(w, p->data.reaction.user_id);
        writer_u64(w, p->data.reaction.seq);
        writer_name(w, p->data.reaction.name);
        writer_u8(w, p->data.reaction.is_active ? 1u : 0u);
        break;
    default:
        break;
    }
}

static void proto_write_auth(Writer *w, const Packet *p) {
    writer_name(w, p->data.auth.name);
    writer_u8(w, (uint8_t)p->data.auth.purpose);
    writer_u8(w, (uint8_t)p->data.auth.method);
    switch (p->data.auth.method) {
    case PROTO_AUTH_TOKEN:
        writer_bytes(w, p->data.auth.token, PROTO_TOKEN_BYTES);
        break;
    case PROTO_AUTH_LOGIN:
        writer_short_text(w, p->data.auth.password);
        break;
    case PROTO_AUTH_REGISTER:
        writer_short_text(w, p->data.auth.password);
        writer_u8(w, p->data.auth.has_legacy_token ? 1u : 0u);
        if (p->data.auth.has_legacy_token) {
            writer_bytes(w, p->data.auth.legacy_token, PROTO_LEGACY_TOKEN_BYTES);
        }
        writer_u8(w, p->data.auth.has_invite ? 1u : 0u);
        if (p->data.auth.has_invite) {
            writer_bytes(w, (const uint8_t *)p->data.auth.invite_code, PROTO_INVITE_CODE_CHARS);
        }
        break;
    case PROTO_AUTH_RESET:
        writer_short_text(w, p->data.auth.password);
        writer_bytes(w, (const uint8_t *)p->data.auth.reset_code, RESET_CODE_CHARS);
        break;
    case PROTO_AUTH_SSO:
        proto_v19_write_sso_auth(w, p);
        break;
    }
}

static void proto_write_profile_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_SET_PROFILE:
        writer_short_text(w, p->data.set_profile.display_name);
        writer_short_text(w, p->data.set_profile.status);
        writer_text(w, p->data.set_profile.bio);
        proto_write_profile_extras(w, &p->data.set_profile.extras);
        break;
    case PACKET_SET_AVATAR:
        writer_u8(w, p->data.set_avatar.has_avatar ? 1u : 0u);
        if (p->data.set_avatar.has_avatar) {
            writer_bytes(w, p->data.set_avatar.sha256, PROTO_SHA256_BYTES);
            writer_u64(w, p->data.set_avatar.size);
        }
        break;
    case PACKET_PROFILE:
        writer_u64(w, p->data.profile.user_id);
        writer_u64(w, p->data.profile.revision);
        writer_short_text(w, p->data.profile.display_name);
        writer_short_text(w, p->data.profile.status);
        writer_text(w, p->data.profile.bio);
        writer_u8(w, p->data.profile.avatar.has_avatar ? 1u : 0u);
        if (p->data.profile.avatar.has_avatar) {
            writer_avatar_ref(w, &p->data.profile.avatar.small);
            writer_avatar_ref(w, &p->data.profile.avatar.large);
        }
        proto_write_profile_extras(w, &p->data.profile.extras);
        break;
    default:
        break;  // SIGN_OUT has no body.
    }
}

static void proto_write_message(Writer *w, const Packet *p) {
    writer_u64(w, p->data.message.message_id);
    writer_u64(w, p->data.message.channel_id);
    writer_u64(w, p->data.message.author_id);
    writer_u64(w, (uint64_t)p->data.message.sent_at_ms);
    writer_text(w, p->data.message.text);
    writer_u8(w, p->data.message.has_attachment ? 1u : 0u);
    if (p->data.message.has_attachment) {
        writer_attachment(w, &p->data.message.attachment);
    }
}

// CHANNEL: id, kind, then the name (named) or the two user ids (DM).
static void proto_write_channel(Writer *w, const Packet *p) {
    writer_u64(w, p->data.channel.channel_id);
    writer_u8(w, (uint8_t)p->data.channel.kind);
    if (p->data.channel.kind == PROTO_CHANNEL_DM) {
        writer_u64(w, p->data.channel.dm_user_ids[0]);
        writer_u64(w, p->data.channel.dm_user_ids[1]);
    } else if (p->data.channel.kind == PROTO_CHANNEL_NAMED) {
        writer_name(w, p->data.channel.name);
    }
    proto_v15_write_channel_tail(w, p);  // GROUP_DM: the tail alone.
    proto_v19_write_channel_tail(w, p);
}

static void proto_write_call_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_CALL_START:
        writer_u64(w, p->data.call_start.channel_id);
        writer_u8(w, p->data.call_start.want_video ? 1u : 0u);
        writer_u8(w, p->data.call_start.relay_only ? 1u : 0u);
        writer_bytes(w, p->data.call_start.media_pubkey, PROTO_KEY_BYTES);
        writer_u32(w, p->data.call_start.local_ip_be);
        writer_u16(w, p->data.call_start.udp_port);
        break;
    case PACKET_CALL_ACCEPT:
        writer_u64(w, p->data.call_accept.call_id);
        writer_u8(w, p->data.call_accept.want_video ? 1u : 0u);
        writer_u8(w, p->data.call_accept.relay_only ? 1u : 0u);
        writer_bytes(w, p->data.call_accept.media_pubkey, PROTO_KEY_BYTES);
        writer_u32(w, p->data.call_accept.local_ip_be);
        writer_u16(w, p->data.call_accept.udp_port);
        break;
    case PACKET_CALL_HANGUP:
        writer_u64(w, p->data.call_hangup.call_id);
        writer_u8(w, (uint8_t)p->data.call_hangup.reason);
        break;
    case PACKET_CALL_MEDIA_STATE:
        writer_u64(w, p->data.call_media_state.call_id);
        writer_u8(w, p->data.call_media_state.is_muted ? 1u : 0u);
        writer_u8(w, p->data.call_media_state.has_video ? 1u : 0u);
        writer_u8(w, p->data.call_media_state.is_speaking ? 1u : 0u);
        break;
    case PACKET_CALL_RING:
        writer_u64(w, p->data.call_ring.call_id);
        writer_u64(w, p->data.call_ring.channel_id);
        writer_u64(w, p->data.call_ring.caller_id);
        writer_u8(w, p->data.call_ring.want_video ? 1u : 0u);
        writer_u8(w, p->data.call_ring.relay_only ? 1u : 0u);
        writer_bytes(w, p->data.call_ring.media_pubkey, PROTO_KEY_BYTES);
        writer_u32(w, p->data.call_ring.peer_ip_be);
        writer_u16(w, p->data.call_ring.peer_udp_port);
        writer_u16(w, p->data.call_ring.relay_udp_port);
        writer_bytes(w, p->data.call_ring.relay_token, PROTO_RELAY_TOKEN_BYTES);
        break;
    case PACKET_CALL_ANSWERED:
        writer_u64(w, p->data.call_answered.call_id);
        writer_u64(w, p->data.call_answered.callee_id);
        writer_u8(w, p->data.call_answered.want_video ? 1u : 0u);
        writer_u8(w, p->data.call_answered.relay_only ? 1u : 0u);
        writer_bytes(w, p->data.call_answered.media_pubkey, PROTO_KEY_BYTES);
        writer_u32(w, p->data.call_answered.peer_ip_be);
        writer_u16(w, p->data.call_answered.peer_udp_port);
        writer_u16(w, p->data.call_answered.relay_udp_port);
        writer_bytes(w, p->data.call_answered.relay_token, PROTO_RELAY_TOKEN_BYTES);
        break;
    case PACKET_CALL_ENDED:
        writer_u64(w, p->data.call_ended.call_id);
        writer_u64(w, p->data.call_ended.by_user_id);
        writer_u8(w, (uint8_t)p->data.call_ended.reason);
        break;
    case PACKET_CALL_STATE:
        writer_u64(w, p->data.call_state.call_id);
        writer_u64(w, p->data.call_state.user_id);
        writer_u8(w, p->data.call_state.is_muted ? 1u : 0u);
        writer_u8(w, p->data.call_state.has_video ? 1u : 0u);
        writer_u8(w, p->data.call_state.is_speaking ? 1u : 0u);
        break;
    default:
        break;
    }
}

static void proto_write_membership_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_LEAVE_CHANNEL:
        writer_u64(w, p->data.leave_channel.channel_id);
        break;
    case PACKET_KICK:
        writer_u64(w, p->data.kick.channel_id);
        writer_u64(w, p->data.kick.user_id);
        break;
    case PACKET_SEND_SENDER_KEY:
        writer_u64(w, p->data.send_sender_key.channel_id);
        writer_u64(w, p->data.send_sender_key.recipient_id);
        writer_u32(w, p->data.send_sender_key.epoch);
        writer_u16(w, (uint16_t)p->data.send_sender_key.ciphertext.len);
        writer_bytes(w, p->data.send_sender_key.ciphertext.ptr, p->data.send_sender_key.ciphertext.len);
        break;
    case PACKET_MEMBER_LEFT:
        writer_u64(w, p->data.member_left.channel_id);
        writer_u64(w, p->data.member_left.user_id);
        writer_u64(w, p->data.member_left.by_user_id);
        break;
    case PACKET_SENDER_KEY:
        writer_u64(w, p->data.sender_key.channel_id);
        writer_u64(w, p->data.sender_key.sender_id);
        writer_u32(w, p->data.sender_key.epoch);
        writer_u16(w, (uint16_t)p->data.sender_key.ciphertext.len);
        writer_bytes(w, p->data.sender_key.ciphertext.ptr, p->data.sender_key.ciphertext.len);
        break;
    default:
        break;
    }
}

static void proto_write_workspace_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_INVITE_LINK_CREATE:
        writer_u64(w, p->data.invite_link_create.expires_in_ms);
        writer_u32(w, p->data.invite_link_create.max_uses);
        break;
    case PACKET_INVITE_LINK_REVOKE:
        writer_u64(w, p->data.invite_link_revoke.invite_id);
        break;
    case PACKET_WORKSPACE_INFO:
        writer_short_text(w, p->data.workspace_info.name);
        writer_u8(w, p->data.workspace_info.has_icon ? 1u : 0u);
        if (p->data.workspace_info.has_icon) {
            writer_bytes(w, p->data.workspace_info.icon_sha256, PROTO_SHA256_BYTES);
            writer_u64(w, p->data.workspace_info.icon_size);
        }
        writer_short_text(w, p->data.workspace_info.server_version);
        writer_u8(w, (uint8_t)p->data.workspace_info.registration);
        writer_u32(w, p->data.workspace_info.features);
        proto_write_profile_field_labels(w, p->data.workspace_info.profile_field_count,
                                         p->data.workspace_info.profile_fields);
        proto_v19_write_workspace_tail(w, p);
        break;
    case PACKET_INVITE_LINK:
        writer_u64(w, p->data.invite_link.invite_id);
        writer_u64(w, p->data.invite_link.creator_id);
        writer_u64(w, (uint64_t)p->data.invite_link.created_at_ms);
        writer_u64(w, (uint64_t)p->data.invite_link.expires_at_ms);
        writer_u32(w, p->data.invite_link.max_uses);
        writer_u32(w, p->data.invite_link.uses_count);
        writer_u8(w, p->data.invite_link.is_revoked ? 1u : 0u);
        writer_u8(w, p->data.invite_link.has_code ? 1u : 0u);
        if (p->data.invite_link.has_code) {
            writer_bytes(w, (const uint8_t *)p->data.invite_link.code, PROTO_INVITE_CODE_CHARS);
        }
        break;
    case PACKET_INVITE_LINK_LIST_DONE:
        writer_u32(w, p->data.invite_link_list_done.count);
        break;
    default:
        break;  // INVITE_LINK_LIST has no body.
    }
}

static void proto_write_productivity_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_PIN_SET:
        writer_u64(w, p->data.pin_set.channel_id);
        writer_u64(w, p->data.pin_set.message_id);
        writer_u8(w, p->data.pin_set.is_pinned ? 1u : 0u);
        break;
    case PACKET_PIN_UPDATE:
        writer_u64(w, p->data.pin_update.channel_id);
        writer_u64(w, p->data.pin_update.message_id);
        writer_u64(w, p->data.pin_update.pinned_by);
        writer_u64(w, (uint64_t)p->data.pin_update.pinned_at_ms);
        writer_u8(w, p->data.pin_update.is_pinned ? 1u : 0u);
        break;
    case PACKET_TYPING:
        writer_u64(w, p->data.typing.channel_id);
        if (p->data.typing.user_id != 0) {
            writer_u64(w, p->data.typing.user_id);
        }
        break;
    case PACKET_READ_CURSOR:
        writer_u64(w, p->data.read_cursor.channel_id);
        writer_u64(w, p->data.read_cursor.last_read_message_id);
        if (p->data.read_cursor.user_id != 0) {
            writer_u64(w, p->data.read_cursor.user_id);
            writer_u64(w, (uint64_t)p->data.read_cursor.read_at_ms);
        } else {
            writer_u8(w, p->data.read_cursor.share_receipt ? 1u : 0u);
        }
        break;
    case PACKET_SCHEDULED_CREATE:
        writer_u64(w, p->data.scheduled_create.channel_id);
        writer_u64(w, (uint64_t)p->data.scheduled_create.deliver_at_ms);
        writer_u64(w, p->data.scheduled_create.parent_id);
        writer_u8(w, p->data.scheduled_create.broadcast_to_channel ? 1u : 0u);
        writer_u8(w, p->data.scheduled_create.has_blob ? 1u : 0u);
        if (p->data.scheduled_create.has_blob) {
            writer_bytes(w, p->data.scheduled_create.blob_sha256, PROTO_SHA256_BYTES);
            writer_u64(w, p->data.scheduled_create.blob_size);
        }
        writer_u16(w, (uint16_t)p->data.scheduled_create.ciphertext.len);
        writer_bytes(w, p->data.scheduled_create.ciphertext.ptr, p->data.scheduled_create.ciphertext.len);
        break;
    case PACKET_SCHEDULED_CANCEL:
        writer_u64(w, p->data.scheduled_cancel.scheduled_id);
        break;
    case PACKET_SCHEDULED_LIST:
        break;  // Empty body.
    case PACKET_SCHEDULED_ITEM:
        writer_u64(w, p->data.scheduled_item.scheduled_id);
        writer_u64(w, p->data.scheduled_item.channel_id);
        writer_u64(w, (uint64_t)p->data.scheduled_item.deliver_at_ms);
        writer_u64(w, (uint64_t)p->data.scheduled_item.created_at_ms);
        writer_u8(w, (uint8_t)p->data.scheduled_item.status);
        break;
    case PACKET_SCHEDULED_LIST_DONE:
        writer_u32(w, p->data.scheduled_list_done.count);
        break;
    case PACKET_BOOKMARK_SYNC:
        writer_u64(w, p->data.bookmark_sync.version);
        if (p->data.bookmark_sync.is_from_server) {
            writer_u64(w, (uint64_t)p->data.bookmark_sync.updated_at_ms);
        }
        writer_u16(w, (uint16_t)p->data.bookmark_sync.blob.len);
        writer_bytes(w, p->data.bookmark_sync.blob.ptr, p->data.bookmark_sync.blob.len);
        break;
    default:
        break;
    }
}

static void proto_write_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_AUTH:
        proto_write_auth(w, p);
        break;
    case PACKET_SET_PROFILE:
    case PACKET_SET_AVATAR:
    case PACKET_SIGN_OUT:
    case PACKET_PROFILE:
        proto_write_profile_body(w, p);
        break;
    case PACKET_SEND_ATTACHMENT:
        writer_u64(w, p->data.send_attachment.channel_id);
        writer_text(w, p->data.send_attachment.text);
        writer_attachment(w, &p->data.send_attachment.attachment);
        break;
    case PACKET_BLOB_PUT:
    case PACKET_BLOB_CHUNK:
    case PACKET_BLOB_GET:
    case PACKET_BLOB_PUT_READY:
    case PACKET_BLOB_PUT_DONE:
    case PACKET_BLOB_DATA:
    case PACKET_BLOB_ERROR:
        proto_write_blob_body(w, p);
        break;
    case PACKET_REACT:
    case PACKET_EMOTE_ADD:
    case PACKET_EMOTE:
    case PACKET_REACTION:
        proto_write_emoji_body(w, p);
        break;
    case PACKET_CREATE_CHANNEL:
        writer_name(w, p->data.create_channel.name);
        writer_u8(w, (uint8_t)p->data.create_channel.visibility);
        break;
    case PACKET_INVITE:
        writer_u64(w, p->data.invite.channel_id);
        writer_name(w, p->data.invite.user_name);
        break;
    case PACKET_SEND_TEXT:
        writer_u64(w, p->data.send_text.channel_id);
        writer_u64(w, p->data.send_text.client_nonce);
        writer_u16(w, (uint16_t)p->data.send_text.text.len);
        writer_bytes(w, p->data.send_text.text.ptr, p->data.send_text.text.len);
        break;
    case PACKET_SYNC:
        writer_u64(w, p->data.sync.channel_id);
        writer_u64(w, p->data.sync.after_id);
        writer_u64(w, p->data.sync.after_reaction_seq);
        break;
    case PACKET_WELCOME:
        writer_u64(w, p->data.welcome.user_id);
        writer_token(w, p->data.welcome.has_token, p->data.welcome.token);
        writer_u8(w, p->data.welcome.account_flags);
        break;
    case PACKET_USER:
        writer_u64(w, p->data.user.user_id);
        writer_u8(w, (uint8_t)p->data.user.presence);
        writer_u8(w, proto_user_flags(p));
        writer_name(w, p->data.user.name);
        writer_u64(w, p->data.user.global_id);
        writer_u8(w, (uint8_t)p->data.user.role);  // v19.
        break;
    case PACKET_CHANNEL:
        proto_write_channel(w, p);
        break;
    case PACKET_OPEN_DM:
        writer_u64(w, p->data.open_dm.user_id);
        break;
    case PACKET_MEMBER:
        writer_u64(w, p->data.member.channel_id);
        writer_u64(w, p->data.member.user_id);
        break;
    case PACKET_MESSAGE:
        proto_write_message(w, p);
        break;
    case PACKET_SYNC_DONE:
        writer_u64(w, p->data.sync_done.channel_id);
        writer_u64(w, p->data.sync_done.up_to_id);
        writer_u64(w, p->data.sync_done.up_to_reaction_seq);
        writer_u8(w, p->data.sync_done.has_more ? 1u : 0u);
        break;
    case PACKET_ERROR:
        writer_u8(w, (uint8_t)p->data.error.code);
        writer_u64(w, p->data.error.channel_id);
        break;
    case PACKET_CALL_START:
    case PACKET_CALL_ACCEPT:
    case PACKET_CALL_HANGUP:
    case PACKET_CALL_MEDIA_STATE:
    case PACKET_CALL_RING:
    case PACKET_CALL_ANSWERED:
    case PACKET_CALL_ENDED:
    case PACKET_CALL_STATE:
        proto_write_call_body(w, p);
        break;
    case PACKET_MESSAGE_ACK:
        writer_u64(w, p->data.message_ack.channel_id);
        writer_u64(w, p->data.message_ack.client_nonce);
        writer_u64(w, p->data.message_ack.message_id);
        writer_u64(w, (uint64_t)p->data.message_ack.sent_at_ms);
        break;
    case PACKET_PUBLISH_IDENTITY:
        writer_bytes(w, p->data.publish_identity.ed25519_pk, PROTO_IDENTITY_BYTES);
        writer_bytes(w, p->data.publish_identity.x25519_pk, PROTO_KEY_BYTES);
        writer_bytes(w, p->data.publish_identity.signature, PROTO_SIGNATURE_BYTES);
        break;
    case PACKET_IDENTITY_KEY:
        writer_u64(w, p->data.identity_key.user_id);
        writer_bytes(w, p->data.identity_key.ed25519_pk, PROTO_IDENTITY_BYTES);
        writer_bytes(w, p->data.identity_key.x25519_pk, PROTO_KEY_BYTES);
        writer_bytes(w, p->data.identity_key.signature, PROTO_SIGNATURE_BYTES);
        break;
    case PACKET_SEND_E2EE:
        writer_u64(w, p->data.send_e2ee.channel_id);
        writer_u64(w, p->data.send_e2ee.client_nonce);
        writer_u8(w, (uint8_t)p->data.send_e2ee.msg_kind);
        writer_u64(w, p->data.send_e2ee.parent_id);
        writer_u64(w, p->data.send_e2ee.target_message_id);
        writer_u8(w, p->data.send_e2ee.broadcast_to_channel ? 1u : 0u);
        writer_u8(w, p->data.send_e2ee.has_blob ? 1u : 0u);
        if (p->data.send_e2ee.has_blob) {
            writer_bytes(w, p->data.send_e2ee.blob_sha256, PROTO_SHA256_BYTES);
            writer_u64(w, p->data.send_e2ee.blob_size);
        }
        writer_u16(w, (uint16_t)p->data.send_e2ee.ciphertext.len);
        writer_bytes(w, p->data.send_e2ee.ciphertext.ptr, p->data.send_e2ee.ciphertext.len);
        if (p->data.send_e2ee.has_blob && p->data.send_e2ee.extra_blob_count > 0) {
            writer_u8(w, p->data.send_e2ee.extra_blob_count);
            for (uint8_t i = 0; i < p->data.send_e2ee.extra_blob_count; i++) {
                writer_bytes(w, p->data.send_e2ee.extra_blob_sha256[i], PROTO_SHA256_BYTES);
                writer_u64(w, p->data.send_e2ee.extra_blob_size[i]);
            }
        }
        break;
    case PACKET_E2EE_MESSAGE:
        writer_u64(w, p->data.e2ee_message.message_id);
        writer_u64(w, p->data.e2ee_message.channel_id);
        writer_u64(w, p->data.e2ee_message.author_id);
        writer_u64(w, (uint64_t)p->data.e2ee_message.sent_at_ms);
        writer_u8(w, (uint8_t)p->data.e2ee_message.msg_kind);
        writer_u64(w, p->data.e2ee_message.parent_id);
        writer_u64(w, p->data.e2ee_message.target_message_id);
        writer_u8(w, p->data.e2ee_message.broadcast_to_channel ? 1u : 0u);
        writer_u8(w, p->data.e2ee_message.has_blob ? 1u : 0u);
        if (p->data.e2ee_message.has_blob) {
            writer_bytes(w, p->data.e2ee_message.blob_sha256, PROTO_SHA256_BYTES);
            writer_u64(w, p->data.e2ee_message.blob_size);
        }
        writer_u16(w, (uint16_t)p->data.e2ee_message.ciphertext.len);
        writer_bytes(w, p->data.e2ee_message.ciphertext.ptr, p->data.e2ee_message.ciphertext.len);
        if (p->data.e2ee_message.has_blob && p->data.e2ee_message.extra_blob_count > 0) {
            writer_u8(w, p->data.e2ee_message.extra_blob_count);
            for (uint8_t i = 0; i < p->data.e2ee_message.extra_blob_count; i++) {
                writer_bytes(w, p->data.e2ee_message.extra_blob_sha256[i], PROTO_SHA256_BYTES);
                writer_u64(w, p->data.e2ee_message.extra_blob_size[i]);
            }
        }
        break;
    case PACKET_LEAVE_CHANNEL:
    case PACKET_KICK:
    case PACKET_SEND_SENDER_KEY:
    case PACKET_MEMBER_LEFT:
    case PACKET_SENDER_KEY:
        proto_write_membership_body(w, p);
        break;
    case PACKET_INVITE_LINK_CREATE:
    case PACKET_INVITE_LINK_REVOKE:
    case PACKET_INVITE_LINK_LIST:
    case PACKET_WORKSPACE_INFO:
    case PACKET_INVITE_LINK:
    case PACKET_INVITE_LINK_LIST_DONE:
        proto_write_workspace_body(w, p);
        break;
    case PACKET_PIN_SET:
    case PACKET_PIN_UPDATE:
    case PACKET_TYPING:
    case PACKET_READ_CURSOR:
    case PACKET_SCHEDULED_CREATE:
    case PACKET_SCHEDULED_CANCEL:
    case PACKET_SCHEDULED_LIST:
    case PACKET_SCHEDULED_ITEM:
    case PACKET_SCHEDULED_LIST_DONE:
    case PACKET_BOOKMARK_SYNC:
        proto_write_productivity_body(w, p);
        break;
    case PACKET_SET_PRESENCE:
    case PACKET_USER_GROUP_SET:
    case PACKET_USER_GROUP:
    case PACKET_CHANGE_PASSWORD:
    case PACKET_DELETE_ACCOUNT:
    case PACKET_TOTP:
    case PACKET_TOTP_VERIFY:
    case PACKET_KEY_BACKUP:
    case PACKET_DEVICE_LINK:
        proto_v14_write_body(w, p);
        break;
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
        proto_v15_write_body(w, p);
        break;
    case PACKET_BACKFILL_ALL:
        writer_u64(w, p->data.backfill_all.cursor_channel_id);
        writer_u64(w, p->data.backfill_all.cursor_after_id);
        writer_u32(w, p->data.backfill_all.max_messages);
        break;
    case PACKET_BACKFILL_DONE:
        writer_u64(w, p->data.backfill_done.next_channel_id);
        writer_u64(w, p->data.backfill_done.next_after_id);
        writer_u8(w, p->data.backfill_done.has_more ? 1u : 0u);
        writer_u32(w, p->data.backfill_done.channels_done);
        writer_u32(w, p->data.backfill_done.total_channels);
        break;
    case PACKET_HUDDLE_START:
    case PACKET_HUDDLE_JOIN:
    case PACKET_HUDDLE_LEAVE:
    case PACKET_HUDDLE_STATE:
    case PACKET_HUDDLE_KEY:
    case PACKET_HUDDLE_PARTICIPANTS:
        proto_v17_write_body(w, p);
        break;
    case PACKET_ADMIN:
    case PACKET_REPORT_MESSAGE:
    case PACKET_ADMIN_RESULT:
    case PACKET_ADMIN_USER:
    case PACKET_ADMIN_AUDIT:
    case PACKET_ADMIN_REPORT:
    case PACKET_ADMIN_STATS:
    case PACKET_ADMIN_LIST_DONE:
    case PACKET_MODERATION:
        proto_v19_write_body(w, p);
        break;
    }
}

ErrCode proto_packet_encode(const Packet *packet, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (packet == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (!proto_packet_is_encodable(packet)) {
        return ERR_INVALID_ARG;
    }
    Writer w = {.out = out, .cap = out_cap, .pos = 0, .has_overflowed = false};
    writer_u8(&w, (uint8_t)packet->type);
    proto_write_body(&w, packet);
    if (w.has_overflowed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    *out_len = w.pos;
    return ERR_OK;
}

// --- Packets: decoding ------------------------------------------------------

bool reader_bool(Reader *r, bool *out) {
    uint8_t value = 0;
    if (!reader_u8(r, &value) || value > 1) {
        return false;  // Only 0 and 1 are legal: no "truthy" garbage.
    }
    *out = (value == 1);
    return true;
}

bool reader_id(Reader *r, uint64_t *out) {
    return reader_u64(r, out) && *out != 0;
}

bool reader_name(Reader *r, StrSlice *out) {
    uint8_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u8(r, &len) || len == 0 || len > PROTO_MAX_NAME_BYTES ||
        !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = str_make((const char *)bytes, len);
    return true;
}

static bool reader_token(Reader *r, bool *out_has, uint8_t out_token[PROTO_TOKEN_BYTES]) {
    const uint8_t *bytes = NULL;
    if (!reader_bool(r, out_has)) {
        return false;
    }
    if (*out_has) {
        if (!reader_take(r, PROTO_TOKEN_BYTES, &bytes)) {
            return false;
        }
        memcpy(out_token, bytes, PROTO_TOKEN_BYTES);
    }
    return true;
}

// Text: u16 length, then bytes. UTF-8 failures are reported distinctly.
static ErrCode reader_text(Reader *r, StrSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len == 0 || len > PROTO_MAX_TEXT_BYTES ||
        !reader_take(r, len, &bytes)) {
        return ERR_MALFORMED_PACKET;
    }
    StrSlice text = str_make((const char *)bytes, len);
    if (!utf8_is_valid(text.ptr, text.len)) {
        return ERR_INVALID_UTF8;
    }
    if (!proto_text_is_valid(text)) {
        return ERR_MALFORMED_PACKET;
    }
    *out = text;
    return ERR_OK;
}

// Caption text: like reader_text but the empty string is allowed.
static ErrCode reader_caption(Reader *r, StrSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len > PROTO_MAX_TEXT_BYTES || !reader_take(r, len, &bytes)) {
        return ERR_MALFORMED_PACKET;
    }
    StrSlice text = str_make((const char *)bytes, len);
    if (len > 0 && !utf8_is_valid(text.ptr, text.len)) {
        return ERR_INVALID_UTF8;
    }
    if (!proto_caption_is_valid(text)) {
        return ERR_MALFORMED_PACKET;
    }
    *out = text;
    return ERR_OK;
}

static bool reader_sha(Reader *r, uint8_t out[PROTO_SHA256_BYTES]) {
    const uint8_t *bytes = NULL;
    if (!reader_take(r, PROTO_SHA256_BYTES, &bytes)) {
        return false;
    }
    memcpy(out, bytes, PROTO_SHA256_BYTES);
    return true;
}

// Every field is range-checked here; the name must be a safe display name.
static bool reader_attachment(Reader *r, Attachment *out) {
    Attachment att = {0};
    uint8_t kind = 0;
    StrSlice name = {0};
    if (!reader_sha(r, att.sha256) || !reader_u64(r, &att.size) || !reader_u8(r, &kind) ||
        !attach_kind_is_valid(kind) || !reader_u16(r, &att.width) || !reader_u16(r, &att.height) ||
        !reader_u32(r, &att.duration_ms)) {
        return false;
    }
    uint8_t name_len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u8(r, &name_len) || name_len == 0 || name_len > ATTACH_MAX_NAME_BYTES ||
        !reader_take(r, name_len, &bytes)) {
        return false;
    }
    name = str_make((const char *)bytes, name_len);
    att.kind = (AttachKind)kind;
    if (!attachment_set_name(&att, name) || !attachment_is_valid(&att)) {
        return false;
    }
    *out = att;
    return true;
}

// Chunk payload: u16 length (1..PROTO_BLOB_CHUNK_BYTES), then bytes.
static bool reader_chunk(Reader *r, ByteSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len == 0 || len > PROTO_BLOB_CHUNK_BYTES ||
        !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = bytes_make(bytes, len);
    return true;
}

static bool proto_type_is_allowed(uint8_t type, ProtoDirection direction) {
    bool is_to_server = type >= (uint8_t)PACKET_AUTH && type <= (uint8_t)PACKET_REPORT_MESSAGE;
    bool is_to_client = type >= (uint8_t)PACKET_WELCOME && type <= (uint8_t)PACKET_MODERATION;
    // v13: TYPING, READ_CURSOR and BOOKMARK_SYNC are valid in both directions
    // (v14 adds the account packets, v15 SIDEBAR_SYNC and DOC_OP, v17 HUDDLE_STATE/KEY).
    if (type == (uint8_t)PACKET_TYPING || type == (uint8_t)PACKET_READ_CURSOR ||
        type == (uint8_t)PACKET_BOOKMARK_SYNC || proto_v14_is_bidirectional(type) ||
        type == (uint8_t)PACKET_SIDEBAR_SYNC || type == (uint8_t)PACKET_DOC_OP ||
        type == (uint8_t)PACKET_FED || proto_v17_is_bidirectional(type)) {
        return true;
    }
    return (direction == PROTO_DIR_TO_SERVER) ? is_to_server : is_to_client;
}

// Short text: u8 length (<= max_len, may be 0), then bytes. Validation of
// the content is the caller's (each field has its own rules).
bool reader_short_text(Reader *r, size_t max_len, StrSlice *out) {
    uint8_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u8(r, &len) || len > max_len || !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = str_make((const char *)bytes, len);
    return true;
}

// Bio: u16 length (<= PROFILE_MAX_BIO_BYTES, may be 0), then bytes.
static bool reader_bio(Reader *r, StrSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len > PROFILE_MAX_BIO_BYTES || !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = str_make((const char *)bytes, len);
    return profile_bio_is_valid(*out);
}

static bool reader_password_method(Reader *r, Packet *p) {
    if (!reader_short_text(r, PASSWORD_MAX_BYTES, &p->data.auth.password) ||
        !password_is_valid(p->data.auth.password)) {
        return false;
    }
    if (p->data.auth.method == PROTO_AUTH_LOGIN) {
        return true;
    }
    const uint8_t *bytes = NULL;
    if (p->data.auth.method == PROTO_AUTH_RESET) {
        if (!reader_take(r, RESET_CODE_CHARS, &bytes) ||
            !reset_code_is_valid(str_make((const char *)bytes, RESET_CODE_CHARS))) {
            return false;
        }
        memcpy(p->data.auth.reset_code, bytes, RESET_CODE_CHARS);
        return true;
    }
    if (!reader_bool(r, &p->data.auth.has_legacy_token)) {
        return false;
    }
    if (p->data.auth.has_legacy_token) {
        if (!reader_take(r, PROTO_LEGACY_TOKEN_BYTES, &bytes)) {
            return false;
        }
        memcpy(p->data.auth.legacy_token, bytes, PROTO_LEGACY_TOKEN_BYTES);
    }
    // v12: an optional invite code, validated before it is copied anywhere.
    if (!reader_bool(r, &p->data.auth.has_invite)) {
        return false;
    }
    if (p->data.auth.has_invite) {
        if (!reader_take(r, PROTO_INVITE_CODE_CHARS, &bytes) ||
            !reset_code_is_valid(str_make((const char *)bytes, PROTO_INVITE_CODE_CHARS))) {
            return false;
        }
        memcpy(p->data.auth.invite_code, bytes, PROTO_INVITE_CODE_CHARS);
    }
    return true;
}

static bool reader_auth(Reader *r, Packet *p) {
    uint8_t purpose = 0;
    uint8_t method = 0;
    if (!reader_name(r, &p->data.auth.name) || !proto_user_name_is_valid(p->data.auth.name) ||
        !reader_u8(r, &purpose) || !reader_u8(r, &method)) {
        return false;
    }
    if (purpose != (uint8_t)PROTO_AUTH_CHAT && purpose != (uint8_t)PROTO_AUTH_DATA) {
        return false;
    }
    p->data.auth.purpose = (ProtoAuthPurpose)purpose;
    if (method == (uint8_t)PROTO_AUTH_TOKEN) {
        p->data.auth.method = PROTO_AUTH_TOKEN;
        const uint8_t *bytes = NULL;
        if (!reader_take(r, PROTO_TOKEN_BYTES, &bytes)) {
            return false;
        }
        memcpy(p->data.auth.token, bytes, PROTO_TOKEN_BYTES);
        return true;
    }
    if (method == (uint8_t)PROTO_AUTH_SSO) {
        p->data.auth.method = PROTO_AUTH_SSO;
        return proto_v19_read_sso_auth(r, p);
    }
    // Passwords only open chat connections: data links reuse the token.
    bool is_password_method = method == (uint8_t)PROTO_AUTH_LOGIN || method == (uint8_t)PROTO_AUTH_REGISTER ||
                              method == (uint8_t)PROTO_AUTH_RESET;
    if (!is_password_method || purpose != (uint8_t)PROTO_AUTH_CHAT) {
        return false;
    }
    p->data.auth.method = (ProtoAuthMethod)method;
    return reader_password_method(r, p);
}

static bool reader_set_profile(Reader *r, Packet *p) {
    return reader_short_text(r, PROFILE_MAX_DISPLAY_NAME_BYTES, &p->data.set_profile.display_name) &&
           profile_display_name_is_valid(p->data.set_profile.display_name) &&
           reader_short_text(r, PROFILE_MAX_STATUS_BYTES, &p->data.set_profile.status) &&
           profile_status_is_valid(p->data.set_profile.status) && reader_bio(r, &p->data.set_profile.bio) &&
           proto_read_profile_extras(r, &p->data.set_profile.extras);
}

static bool reader_set_avatar(Reader *r, Packet *p) {
    if (!reader_bool(r, &p->data.set_avatar.has_avatar)) {
        return false;
    }
    if (!p->data.set_avatar.has_avatar) {
        return true;
    }
    return reader_sha(r, p->data.set_avatar.sha256) && reader_u64(r, &p->data.set_avatar.size) &&
           p->data.set_avatar.size >= 1 && p->data.set_avatar.size <= AVATAR_MAX_SOURCE_BYTES;
}

static ErrCode proto_decode_send_attachment(Reader *r, Packet *p) {
    if (!reader_id(r, &p->data.send_attachment.channel_id)) {
        return ERR_MALFORMED_PACKET;
    }
    ErrCode err = reader_caption(r, &p->data.send_attachment.text);
    if (err != ERR_OK) {
        return err;
    }
    return reader_attachment(r, &p->data.send_attachment.attachment) ? ERR_OK : ERR_MALFORMED_PACKET;
}

static bool reader_blob_chunk(Reader *r, Packet *p) {
    return reader_sha(r, p->data.blob_chunk.sha256) && reader_u64(r, &p->data.blob_chunk.offset) &&
           reader_chunk(r, &p->data.blob_chunk.data) &&
           proto_chunk_is_valid(p->data.blob_chunk.data, p->data.blob_chunk.offset, ATTACH_MAX_BYTES);
}

static bool reader_react(Reader *r, Packet *p) {
    return reader_id(r, &p->data.react.channel_id) && reader_id(r, &p->data.react.message_id) &&
           reader_name(r, &p->data.react.name) && emoji_name_is_valid(p->data.react.name) &&
           reader_bool(r, &p->data.react.is_add);
}

static bool reader_emote_add(Reader *r, Packet *p) {
    return reader_name(r, &p->data.emote_add.name) && emote_name_is_valid(p->data.emote_add.name) &&
           reader_sha(r, p->data.emote_add.sha256) && reader_u64(r, &p->data.emote_add.size) &&
           p->data.emote_add.size >= 1 && p->data.emote_add.size <= EMOTE_MAX_BYTES;
}

bool reader_fixed_bytes(Reader *r, uint8_t *out, size_t count) {
    const uint8_t *bytes = NULL;
    if (!reader_take(r, count, &bytes)) {
        return false;
    }
    memcpy(out, bytes, count);
    return true;
}

static bool reader_call_to_server(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_CALL_START:
        return reader_id(r, &p->data.call_start.channel_id) &&
               reader_bool(r, &p->data.call_start.want_video) &&
               reader_bool(r, &p->data.call_start.relay_only) &&
               reader_fixed_bytes(r, p->data.call_start.media_pubkey, PROTO_KEY_BYTES) &&
               reader_u32(r, &p->data.call_start.local_ip_be) &&
               reader_u16(r, &p->data.call_start.udp_port);
    case PACKET_CALL_ACCEPT:
        return reader_id(r, &p->data.call_accept.call_id) &&
               reader_bool(r, &p->data.call_accept.want_video) &&
               reader_bool(r, &p->data.call_accept.relay_only) &&
               reader_fixed_bytes(r, p->data.call_accept.media_pubkey, PROTO_KEY_BYTES) &&
               reader_u32(r, &p->data.call_accept.local_ip_be) &&
               reader_u16(r, &p->data.call_accept.udp_port);
    case PACKET_CALL_HANGUP: {
        uint8_t reason = 0;
        if (!reader_id(r, &p->data.call_hangup.call_id) || !reader_u8(r, &reason) ||
            !proto_call_end_is_known(reason)) {
            return false;
        }
        p->data.call_hangup.reason = (ProtoCallEndReason)reason;
        return true;
    }
    case PACKET_CALL_MEDIA_STATE:
        return reader_id(r, &p->data.call_media_state.call_id) &&
               reader_bool(r, &p->data.call_media_state.is_muted) &&
               reader_bool(r, &p->data.call_media_state.has_video) &&
               reader_bool(r, &p->data.call_media_state.is_speaking);
    default:
        return false;
    }
}

// epoch (non-zero u32) + u16 length + 1..PROTO_MAX_SENDER_KEY_BYTES bytes.
static bool reader_sender_key_body(Reader *r, uint32_t *out_epoch, ByteSlice *out_ct) {
    uint16_t clen = 0;
    const uint8_t *cbytes = NULL;
    if (!reader_u32(r, out_epoch) || *out_epoch == 0 || !reader_u16(r, &clen) || clen == 0 ||
        clen > PROTO_MAX_SENDER_KEY_BYTES || !reader_take(r, clen, &cbytes)) {
        return false;
    }
    *out_ct = bytes_make(cbytes, clen);
    return true;
}

static ErrCode proto_decode_to_server(Reader *r, Packet *p) {
    bool ok = false;
    switch (p->type) {
    case PACKET_AUTH:
        ok = reader_auth(r, p);
        break;
    case PACKET_SEND_ATTACHMENT:
        return proto_decode_send_attachment(r, p);
    case PACKET_BLOB_PUT:
        ok = reader_sha(r, p->data.blob_put.sha256) && reader_u64(r, &p->data.blob_put.size) &&
             reader_u64(r, &p->data.blob_put.resume_offset) &&
             p->data.blob_put.size >= 1 && p->data.blob_put.size <= ATTACH_MAX_BYTES &&
             p->data.blob_put.resume_offset < p->data.blob_put.size;
        break;
    case PACKET_BLOB_CHUNK:
        ok = reader_blob_chunk(r, p);
        break;
    case PACKET_BLOB_GET:
        ok = reader_sha(r, p->data.blob_get.sha256);
        break;
    case PACKET_CREATE_CHANNEL: {
        uint8_t visibility = 0;
        ok = reader_name(r, &p->data.create_channel.name) &&
             proto_channel_name_is_valid(p->data.create_channel.name) && reader_u8(r, &visibility) &&
             proto_visibility_is_known(visibility);
        p->data.create_channel.visibility = (ProtoVisibility)visibility;
        break;
    }
    case PACKET_INVITE:
        ok = reader_id(r, &p->data.invite.channel_id) && reader_name(r, &p->data.invite.user_name) &&
             proto_user_name_is_valid(p->data.invite.user_name);
        break;
    case PACKET_SEND_TEXT:
        if (!reader_id(r, &p->data.send_text.channel_id) ||
            !reader_u64(r, &p->data.send_text.client_nonce)) {
            return ERR_MALFORMED_PACKET;
        }
        return reader_text(r, &p->data.send_text.text);
    case PACKET_SYNC:
        ok = reader_id(r, &p->data.sync.channel_id) && reader_u64(r, &p->data.sync.after_id) &&
             reader_u64(r, &p->data.sync.after_reaction_seq);
        break;
    case PACKET_REACT:
        ok = reader_react(r, p);
        break;
    case PACKET_EMOTE_ADD:
        ok = reader_emote_add(r, p);
        break;
    case PACKET_SET_PROFILE:
        ok = reader_set_profile(r, p);
        break;
    case PACKET_SET_AVATAR:
        ok = reader_set_avatar(r, p);
        break;
    case PACKET_SIGN_OUT:
        ok = true;  // No body.
        break;
    case PACKET_OPEN_DM:
        ok = reader_id(r, &p->data.open_dm.user_id);
        break;
    case PACKET_CALL_START:
    case PACKET_CALL_ACCEPT:
    case PACKET_CALL_HANGUP:
    case PACKET_CALL_MEDIA_STATE:
        ok = reader_call_to_server(r, p);
        break;
    case PACKET_PUBLISH_IDENTITY:
        ok = reader_fixed_bytes(r, p->data.publish_identity.ed25519_pk, PROTO_IDENTITY_BYTES) &&
             reader_fixed_bytes(r, p->data.publish_identity.x25519_pk, PROTO_KEY_BYTES) &&
             reader_fixed_bytes(r, p->data.publish_identity.signature, PROTO_SIGNATURE_BYTES);
        break;
    case PACKET_SEND_E2EE: {
        uint8_t kind_raw = 0;
        uint16_t clen = 0;
        const uint8_t *cbytes = NULL;
        ok = reader_id(r, &p->data.send_e2ee.channel_id) &&
             reader_u64(r, &p->data.send_e2ee.client_nonce) &&
             reader_u8(r, &kind_raw) && proto_msg_kind_is_known(kind_raw) &&
             reader_u64(r, &p->data.send_e2ee.parent_id) &&
             reader_u64(r, &p->data.send_e2ee.target_message_id) &&
             reader_bool(r, &p->data.send_e2ee.broadcast_to_channel) &&
             reader_bool(r, &p->data.send_e2ee.has_blob);
        if (ok) {
            p->data.send_e2ee.msg_kind = (ProtoMsgKind)kind_raw;
            ok = proto_e2ee_meta_is_valid(p->data.send_e2ee.msg_kind, p->data.send_e2ee.parent_id,
                                          p->data.send_e2ee.target_message_id,
                                          p->data.send_e2ee.broadcast_to_channel,
                                          p->data.send_e2ee.has_blob);
        }
        if (ok && p->data.send_e2ee.has_blob) {
            ok = reader_sha(r, p->data.send_e2ee.blob_sha256) &&
                 reader_u64(r, &p->data.send_e2ee.blob_size) &&
                 p->data.send_e2ee.blob_size >= 1 &&
                 p->data.send_e2ee.blob_size <= ATTACH_MAX_BYTES;
        }
        if (ok) {
            ok = reader_u16(r, &clen) && clen >= 1 && clen <= PROTO_MAX_E2EE_BYTES &&
                 reader_take(r, clen, &cbytes);
            if (ok) {
                p->data.send_e2ee.ciphertext = bytes_make(cbytes, clen);
            }
        }
        if (ok && p->data.send_e2ee.has_blob && !reader_is_done(r)) {
            ok = reader_u8(r, &p->data.send_e2ee.extra_blob_count) &&
                 p->data.send_e2ee.extra_blob_count >= 1 &&
                 p->data.send_e2ee.extra_blob_count < ATTACH_MAX_PER_MESSAGE;
            for (uint8_t i = 0; ok && i < p->data.send_e2ee.extra_blob_count; i++) {
                ok = reader_sha(r, p->data.send_e2ee.extra_blob_sha256[i]) &&
                     reader_u64(r, &p->data.send_e2ee.extra_blob_size[i]) &&
                     p->data.send_e2ee.extra_blob_size[i] >= 1 &&
                     p->data.send_e2ee.extra_blob_size[i] <= ATTACH_MAX_BYTES;
            }
        }
        break;
    }
    case PACKET_LEAVE_CHANNEL:
        ok = reader_id(r, &p->data.leave_channel.channel_id);
        break;
    case PACKET_KICK:
        ok = reader_id(r, &p->data.kick.channel_id) && reader_id(r, &p->data.kick.user_id);
        break;
    case PACKET_SEND_SENDER_KEY:
        ok = reader_id(r, &p->data.send_sender_key.channel_id) &&
             reader_id(r, &p->data.send_sender_key.recipient_id) &&
             reader_sender_key_body(r, &p->data.send_sender_key.epoch,
                                    &p->data.send_sender_key.ciphertext);
        break;
    case PACKET_INVITE_LINK_CREATE:
        ok = reader_u64(r, &p->data.invite_link_create.expires_in_ms) &&
             reader_u32(r, &p->data.invite_link_create.max_uses) &&
             proto_invite_limits_are_valid(p->data.invite_link_create.expires_in_ms,
                                           p->data.invite_link_create.max_uses);
        break;
    case PACKET_INVITE_LINK_REVOKE:
        ok = reader_id(r, &p->data.invite_link_revoke.invite_id);
        break;
    case PACKET_INVITE_LINK_LIST:
        ok = true;  // No body.
        break;
    case PACKET_PIN_SET:
        ok = reader_id(r, &p->data.pin_set.channel_id) && reader_id(r, &p->data.pin_set.message_id) &&
             reader_bool(r, &p->data.pin_set.is_pinned);
        break;
    case PACKET_TYPING:
        ok = reader_id(r, &p->data.typing.channel_id);
        break;
    case PACKET_READ_CURSOR:
        ok = reader_id(r, &p->data.read_cursor.channel_id) &&
             reader_u64(r, &p->data.read_cursor.last_read_message_id) &&
             reader_bool(r, &p->data.read_cursor.share_receipt);
        break;
    case PACKET_SCHEDULED_CREATE: {
        uint64_t deliver_at = 0;
        uint16_t clen = 0;
        const uint8_t *cbytes = NULL;
        ok = reader_id(r, &p->data.scheduled_create.channel_id) &&
             reader_u64(r, &deliver_at) && deliver_at > 0 && deliver_at <= (uint64_t)INT64_MAX &&
             reader_u64(r, &p->data.scheduled_create.parent_id) &&
             reader_bool(r, &p->data.scheduled_create.broadcast_to_channel) &&
             (!p->data.scheduled_create.broadcast_to_channel ||
              p->data.scheduled_create.parent_id != 0) &&
             reader_bool(r, &p->data.scheduled_create.has_blob);
        if (ok) {
            p->data.scheduled_create.deliver_at_ms = (int64_t)deliver_at;
        }
        if (ok && p->data.scheduled_create.has_blob) {
            ok = reader_sha(r, p->data.scheduled_create.blob_sha256) &&
                 reader_u64(r, &p->data.scheduled_create.blob_size) &&
                 p->data.scheduled_create.blob_size >= 1 &&
                 p->data.scheduled_create.blob_size <= ATTACH_MAX_BYTES;
        }
        if (ok) {
            ok = reader_u16(r, &clen) && clen >= 1 && clen <= PROTO_MAX_E2EE_BYTES &&
                 reader_take(r, clen, &cbytes);
            if (ok) {
                p->data.scheduled_create.ciphertext = bytes_make(cbytes, clen);
            }
        }
        break;
    }
    case PACKET_SCHEDULED_CANCEL:
        ok = reader_id(r, &p->data.scheduled_cancel.scheduled_id);
        break;
    case PACKET_SCHEDULED_LIST:
        ok = true;
        break;
    case PACKET_BOOKMARK_SYNC: {
        uint16_t blen = 0;
        const uint8_t *bbytes = NULL;
        p->data.bookmark_sync.is_from_server = false;
        ok = reader_id(r, &p->data.bookmark_sync.version) &&
             reader_u16(r, &blen) && blen >= 1 && blen <= PROTO_MAX_BOOKMARK_BLOB_BYTES &&
             reader_take(r, blen, &bbytes);
        if (ok) {
            p->data.bookmark_sync.blob = bytes_make(bbytes, blen);
        }
        break;
    }
    case PACKET_BACKFILL_ALL:
        ok = reader_u64(r, &p->data.backfill_all.cursor_channel_id) &&
             reader_u64(r, &p->data.backfill_all.cursor_after_id) &&
             reader_u32(r, &p->data.backfill_all.max_messages) &&
             p->data.backfill_all.max_messages >= 1 &&
             p->data.backfill_all.max_messages <= PROTO_BACKFILL_MAX_MESSAGES;
        break;
    default:
        if (proto_v19_owns(p->type)) {
            ok = proto_v19_decode_to_server(r, p);
        } else if (proto_v17_owns(p->type)) {
            ok = proto_v17_decode_to_server(r, p);
        } else if (proto_v15_owns(p->type)) {
            ok = proto_v15_decode_to_server(r, p);
        } else {
            ok = proto_v14_owns(p->type) && proto_v14_decode_to_server(r, p);
        }
        break;
    }
    return ok ? ERR_OK : ERR_MALFORMED_PACKET;
}

// v12: every field is bounded and validated before the slice is kept.
static bool reader_workspace_info(Reader *r, Packet *p) {
    uint8_t registration = 0;
    if (!reader_short_text(r, PROTO_MAX_WORKSPACE_NAME_BYTES, &p->data.workspace_info.name) ||
        !proto_workspace_name_is_valid(p->data.workspace_info.name) ||
        !reader_bool(r, &p->data.workspace_info.has_icon)) {
        return false;
    }
    if (p->data.workspace_info.has_icon &&
        (!reader_sha(r, p->data.workspace_info.icon_sha256) ||
         !reader_u64(r, &p->data.workspace_info.icon_size) || p->data.workspace_info.icon_size == 0 ||
         p->data.workspace_info.icon_size > AVATAR_MAX_SOURCE_BYTES)) {
        return false;
    }
    if (!reader_short_text(r, PROTO_MAX_SERVER_VERSION_BYTES, &p->data.workspace_info.server_version) ||
        !proto_server_version_is_valid(p->data.workspace_info.server_version) ||
        !reader_u8(r, &registration) || !proto_registration_is_known(registration)) {
        return false;
    }
    p->data.workspace_info.registration = (ProtoRegistration)registration;
    return reader_u32(r, &p->data.workspace_info.features) &&
           proto_read_profile_field_labels(r, &p->data.workspace_info.profile_field_count,
                                           p->data.workspace_info.profile_fields) &&
           proto_v19_read_workspace_tail(r, p);
}

static bool reader_invite_link(Reader *r, Packet *p) {
    uint64_t created = 0;
    uint64_t expires = 0;
    if (!reader_id(r, &p->data.invite_link.invite_id) || !reader_u64(r, &p->data.invite_link.creator_id) ||
        !reader_u64(r, &created) || !reader_u64(r, &expires) || created > (uint64_t)INT64_MAX ||
        expires > (uint64_t)INT64_MAX || !reader_u32(r, &p->data.invite_link.max_uses) ||
        p->data.invite_link.max_uses > PROTO_MAX_INVITE_USES || !reader_u32(r, &p->data.invite_link.uses_count) ||
        !reader_bool(r, &p->data.invite_link.is_revoked) || !reader_bool(r, &p->data.invite_link.has_code)) {
        return false;
    }
    p->data.invite_link.created_at_ms = (int64_t)created;
    p->data.invite_link.expires_at_ms = (int64_t)expires;
    if (!p->data.invite_link.has_code) {
        return true;
    }
    const uint8_t *bytes = NULL;
    if (!reader_take(r, PROTO_INVITE_CODE_CHARS, &bytes) ||
        !reset_code_is_valid(str_make((const char *)bytes, PROTO_INVITE_CODE_CHARS))) {
        return false;
    }
    memcpy(p->data.invite_link.code, bytes, PROTO_INVITE_CODE_CHARS);
    return true;
}

static bool proto_decode_error_body(Reader *r, Packet *p) {
    uint8_t code = 0;
    if (!reader_u8(r, &code) || !proto_error_is_known(code)) {
        return false;
    }
    p->data.error.code = (ProtoError)code;
    return reader_u64(r, &p->data.error.channel_id);
}

static ErrCode proto_decode_message(Reader *r, Packet *p) {
    uint64_t sent_at = 0;
    if (!reader_id(r, &p->data.message.message_id) || !reader_id(r, &p->data.message.channel_id) ||
        !reader_id(r, &p->data.message.author_id) || !reader_u64(r, &sent_at)) {
        return ERR_MALFORMED_PACKET;
    }
    p->data.message.sent_at_ms = (int64_t)sent_at;
    ErrCode err = reader_caption(r, &p->data.message.text);
    if (err != ERR_OK) {
        return err;
    }
    if (!reader_bool(r, &p->data.message.has_attachment)) {
        return ERR_MALFORMED_PACKET;
    }
    if (!p->data.message.has_attachment) {
        // A message is text, an attachment, or both: never empty.
        return (p->data.message.text.len > 0) ? ERR_OK : ERR_MALFORMED_PACKET;
    }
    return reader_attachment(r, &p->data.message.attachment) ? ERR_OK : ERR_MALFORMED_PACKET;
}

static bool reader_blob_data(Reader *r, Packet *p) {
    return reader_sha(r, p->data.blob_data.sha256) && reader_u64(r, &p->data.blob_data.total) &&
           reader_u64(r, &p->data.blob_data.offset) && reader_chunk(r, &p->data.blob_data.data) &&
           proto_chunk_is_valid(p->data.blob_data.data, p->data.blob_data.offset,
                                p->data.blob_data.total);
}

static bool reader_blob_error(Reader *r, Packet *p) {
    uint8_t code = 0;
    if (!reader_sha(r, p->data.blob_error.sha256) || !reader_u8(r, &code) ||
        !proto_error_is_known(code)) {
        return false;
    }
    p->data.blob_error.code = (ProtoError)code;
    return true;
}

static bool proto_decode_blob_to_client(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_BLOB_PUT_READY:
        return reader_sha(r, p->data.blob_put_ready.sha256) &&
               reader_bool(r, &p->data.blob_put_ready.need_data) &&
               reader_u64(r, &p->data.blob_put_ready.resume_offset) &&
               reader_u64(r, &p->data.blob_put_ready.quota_used_bytes) &&
               reader_u64(r, &p->data.blob_put_ready.quota_limit_bytes) &&
               (p->data.blob_put_ready.need_data || p->data.blob_put_ready.resume_offset == 0);
    case PACKET_BLOB_PUT_DONE: return reader_sha(r, p->data.blob_put_done.sha256);
    case PACKET_BLOB_DATA:     return reader_blob_data(r, p);
    case PACKET_BLOB_ERROR:    return reader_blob_error(r, p);
    default:                   return false;
    }
}

static bool reader_emote(Reader *r, Packet *p) {
    return reader_id(r, &p->data.emote.emote_id) && reader_id(r, &p->data.emote.creator_id) &&
           reader_name(r, &p->data.emote.name) && emote_name_is_valid(p->data.emote.name) &&
           reader_sha(r, p->data.emote.sha256) && reader_u64(r, &p->data.emote.size) &&
           p->data.emote.size >= 1 && p->data.emote.size <= EMOTE_MAX_BYTES &&
           reader_bool(r, &p->data.emote.is_deleted);
}

static bool reader_reaction(Reader *r, Packet *p) {
    return reader_id(r, &p->data.reaction.channel_id) && reader_id(r, &p->data.reaction.message_id) &&
           reader_id(r, &p->data.reaction.user_id) && reader_id(r, &p->data.reaction.seq) &&
           reader_name(r, &p->data.reaction.name) && emoji_name_is_valid(p->data.reaction.name) &&
           reader_bool(r, &p->data.reaction.is_active);
}

static bool reader_avatar_ref(Reader *r, AvatarRef *out) {
    return reader_sha(r, out->sha256) && reader_u64(r, &out->size) && avatar_ref_is_valid(out);
}

static bool reader_profile(Reader *r, Packet *p) {
    if (!reader_id(r, &p->data.profile.user_id) || !reader_id(r, &p->data.profile.revision) ||
        !reader_short_text(r, PROFILE_MAX_DISPLAY_NAME_BYTES, &p->data.profile.display_name) ||
        !profile_display_name_is_valid(p->data.profile.display_name) ||
        !reader_short_text(r, PROFILE_MAX_STATUS_BYTES, &p->data.profile.status) ||
        !profile_status_is_valid(p->data.profile.status) || !reader_bio(r, &p->data.profile.bio) ||
        !reader_bool(r, &p->data.profile.avatar.has_avatar)) {
        return false;
    }
    if (p->data.profile.avatar.has_avatar &&
        (!reader_avatar_ref(r, &p->data.profile.avatar.small) ||
         !reader_avatar_ref(r, &p->data.profile.avatar.large))) {
        return false;
    }
    return proto_read_profile_extras(r, &p->data.profile.extras);
}

// v14: presence (never above DND) and flags (only known bits).
static bool reader_user(Reader *r, Packet *p) {
    uint8_t presence = 0;
    uint8_t flags = 0;
    const uint8_t known = (uint8_t)(PROTO_USER_DEACTIVATED | PROTO_USER_GUEST | PROTO_USER_REMOTE);
    if (!reader_id(r, &p->data.user.user_id) || !reader_u8(r, &presence) ||
        presence > (uint8_t)PROTO_PRESENCE_DND || !reader_u8(r, &flags) || (flags & ~known) != 0) {
        return false;
    }
    p->data.user.presence = (ProtoPresence)presence;
    p->data.user.is_deactivated = (flags & (uint8_t)PROTO_USER_DEACTIVATED) != 0;
    p->data.user.is_guest = (flags & (uint8_t)PROTO_USER_GUEST) != 0;
    p->data.user.is_remote = (flags & (uint8_t)PROTO_USER_REMOTE) != 0;
    uint8_t role = 0;
    if (!reader_name(r, &p->data.user.name) ||
        !proto_user_packet_name_is_valid(p->data.user.is_remote, p->data.user.name) ||
        !reader_id(r, &p->data.user.global_id) || !reader_u8(r, &role) || !proto_role_is_known(role)) {
        return false;
    }
    p->data.user.role = (ProtoRole)role;  // v19.
    return true;
}

static bool reader_channel_head(Reader *r, Packet *p) {
    uint8_t kind = 0;
    if (!reader_id(r, &p->data.channel.channel_id) || !reader_u8(r, &kind)) {
        return false;
    }
    if (kind == (uint8_t)PROTO_CHANNEL_NAMED) {
        p->data.channel.kind = PROTO_CHANNEL_NAMED;
        return reader_name(r, &p->data.channel.name) && proto_channel_name_is_valid(p->data.channel.name);
    }
    if (kind == (uint8_t)PROTO_CHANNEL_GROUP_DM) {
        p->data.channel.kind = PROTO_CHANNEL_GROUP_DM;
        return true;  // No name and no ids: its members arrive as MEMBER packets.
    }
    if (kind != (uint8_t)PROTO_CHANNEL_DM) {
        return false;
    }
    p->data.channel.kind = PROTO_CHANNEL_DM;
    uint64_t *ids = p->data.channel.dm_user_ids;
    // Canonical order only: a hub that sends (b, a) is not speaking v6.
    return reader_id(r, &ids[0]) && reader_id(r, &ids[1]) && ids[0] <= ids[1];
}

static bool reader_channel(Reader *r, Packet *p) {
    return reader_channel_head(r, p) && proto_v15_read_channel_tail(r, p) && proto_v19_read_channel_tail(r, p);
}

static bool reader_call_to_client(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_CALL_RING:
        return reader_id(r, &p->data.call_ring.call_id) &&
               reader_id(r, &p->data.call_ring.channel_id) &&
               reader_id(r, &p->data.call_ring.caller_id) &&
               reader_bool(r, &p->data.call_ring.want_video) &&
               reader_bool(r, &p->data.call_ring.relay_only) &&
               reader_fixed_bytes(r, p->data.call_ring.media_pubkey, PROTO_KEY_BYTES) &&
               reader_u32(r, &p->data.call_ring.peer_ip_be) &&
               reader_u16(r, &p->data.call_ring.peer_udp_port) &&
               reader_u16(r, &p->data.call_ring.relay_udp_port) &&
               reader_fixed_bytes(r, p->data.call_ring.relay_token, PROTO_RELAY_TOKEN_BYTES);
    case PACKET_CALL_ANSWERED:
        return reader_id(r, &p->data.call_answered.call_id) &&
               reader_id(r, &p->data.call_answered.callee_id) &&
               reader_bool(r, &p->data.call_answered.want_video) &&
               reader_bool(r, &p->data.call_answered.relay_only) &&
               reader_fixed_bytes(r, p->data.call_answered.media_pubkey, PROTO_KEY_BYTES) &&
               reader_u32(r, &p->data.call_answered.peer_ip_be) &&
               reader_u16(r, &p->data.call_answered.peer_udp_port) &&
               reader_u16(r, &p->data.call_answered.relay_udp_port) &&
               reader_fixed_bytes(r, p->data.call_answered.relay_token, PROTO_RELAY_TOKEN_BYTES);
    case PACKET_CALL_ENDED: {
        uint8_t reason = 0;
        if (!reader_id(r, &p->data.call_ended.call_id) ||
            !reader_u64(r, &p->data.call_ended.by_user_id) ||
            !reader_u8(r, &reason) || !proto_call_end_is_known(reason)) {
            return false;
        }
        p->data.call_ended.reason = (ProtoCallEndReason)reason;
        return true;
    }
    case PACKET_CALL_STATE:
        return reader_id(r, &p->data.call_state.call_id) &&
               reader_id(r, &p->data.call_state.user_id) &&
               reader_bool(r, &p->data.call_state.is_muted) &&
               reader_bool(r, &p->data.call_state.has_video) &&
               reader_bool(r, &p->data.call_state.is_speaking);
    default:
        return false;
    }
}

// Hub timestamps are non-negative i64 carried as u64.
bool reader_time_ms(Reader *r, int64_t *out) {
    uint64_t raw = 0;
    if (!reader_u64(r, &raw) || raw > (uint64_t)INT64_MAX) {
        return false;
    }
    *out = (int64_t)raw;
    return true;
}

// v13 server->client pins, typing and read cursors.
static bool reader_productivity_to_client(Reader *r, Packet *p) {
    switch (p->type) {
    case PACKET_PIN_UPDATE:
        return reader_id(r, &p->data.pin_update.channel_id) && reader_id(r, &p->data.pin_update.message_id) &&
               reader_id(r, &p->data.pin_update.pinned_by) &&
               reader_time_ms(r, &p->data.pin_update.pinned_at_ms) &&
               reader_bool(r, &p->data.pin_update.is_pinned);
    case PACKET_TYPING:
        return reader_id(r, &p->data.typing.channel_id) && reader_id(r, &p->data.typing.user_id);
    case PACKET_READ_CURSOR:
        return reader_id(r, &p->data.read_cursor.channel_id) &&
               reader_u64(r, &p->data.read_cursor.last_read_message_id) &&
               reader_id(r, &p->data.read_cursor.user_id) &&
               reader_time_ms(r, &p->data.read_cursor.read_at_ms);
    case PACKET_SCHEDULED_ITEM: {
        uint8_t status_raw = 0;
        if (!reader_id(r, &p->data.scheduled_item.scheduled_id) ||
            !reader_id(r, &p->data.scheduled_item.channel_id) ||
            !reader_time_ms(r, &p->data.scheduled_item.deliver_at_ms) ||
            p->data.scheduled_item.deliver_at_ms <= 0 ||
            !reader_time_ms(r, &p->data.scheduled_item.created_at_ms) ||
            !reader_u8(r, &status_raw) || !proto_sched_status_is_known(status_raw)) {
            return false;
        }
        p->data.scheduled_item.status = (ProtoScheduledStatus)status_raw;
        return true;
    }
    case PACKET_SCHEDULED_LIST_DONE:
        return reader_u32(r, &p->data.scheduled_list_done.count);
    case PACKET_BOOKMARK_SYNC: {
        uint16_t blen = 0;
        const uint8_t *bbytes = NULL;
        p->data.bookmark_sync.is_from_server = true;
        if (!reader_id(r, &p->data.bookmark_sync.version) ||
            !reader_time_ms(r, &p->data.bookmark_sync.updated_at_ms) ||
            !reader_u16(r, &blen) || blen == 0 || blen > PROTO_MAX_BOOKMARK_BLOB_BYTES ||
            !reader_take(r, blen, &bbytes)) {
            return false;
        }
        p->data.bookmark_sync.blob = bytes_make(bbytes, blen);
        return true;
    }
    default:
        return false;
    }
}

static ErrCode proto_decode_to_client(Reader *r, Packet *p) {
    bool ok = false;
    switch (p->type) {
    case PACKET_WELCOME:
        ok = reader_id(r, &p->data.welcome.user_id) &&
             reader_token(r, &p->data.welcome.has_token, p->data.welcome.token) &&
             reader_u8(r, &p->data.welcome.account_flags);
        break;
    case PACKET_USER:
        ok = reader_user(r, p);
        break;
    case PACKET_CHANNEL:
        ok = reader_channel(r, p);
        break;
    case PACKET_MEMBER:
        ok = reader_id(r, &p->data.member.channel_id) && reader_id(r, &p->data.member.user_id);
        break;
    case PACKET_MESSAGE:
        return proto_decode_message(r, p);
    case PACKET_SYNC_DONE:
        ok = reader_id(r, &p->data.sync_done.channel_id) && reader_u64(r, &p->data.sync_done.up_to_id) &&
             reader_u64(r, &p->data.sync_done.up_to_reaction_seq) && reader_bool(r, &p->data.sync_done.has_more);
        break;
    case PACKET_EMOTE:
        ok = reader_emote(r, p);
        break;
    case PACKET_REACTION:
        ok = reader_reaction(r, p);
        break;
    case PACKET_PROFILE:
        ok = reader_profile(r, p);
        break;
    case PACKET_ERROR:
        ok = proto_decode_error_body(r, p);
        break;
    case PACKET_BLOB_PUT_READY:
    case PACKET_BLOB_PUT_DONE:
    case PACKET_BLOB_DATA:
    case PACKET_BLOB_ERROR:
        ok = proto_decode_blob_to_client(r, p);
        break;
    case PACKET_CALL_RING:
    case PACKET_CALL_ANSWERED:
    case PACKET_CALL_ENDED:
    case PACKET_CALL_STATE:
        ok = reader_call_to_client(r, p);
        break;
    case PACKET_MESSAGE_ACK: {
        uint64_t sent_at = 0;
        ok = reader_id(r, &p->data.message_ack.channel_id) &&
             reader_id(r, &p->data.message_ack.client_nonce) &&
             reader_id(r, &p->data.message_ack.message_id) && reader_u64(r, &sent_at);
        if (ok) {
            p->data.message_ack.sent_at_ms = (int64_t)sent_at;
        }
        break;
    }
    case PACKET_IDENTITY_KEY:
        ok = reader_id(r, &p->data.identity_key.user_id) &&
             reader_fixed_bytes(r, p->data.identity_key.ed25519_pk, PROTO_IDENTITY_BYTES) &&
             reader_fixed_bytes(r, p->data.identity_key.x25519_pk, PROTO_KEY_BYTES) &&
             reader_fixed_bytes(r, p->data.identity_key.signature, PROTO_SIGNATURE_BYTES);
        break;
    case PACKET_E2EE_MESSAGE: {
        uint64_t sent_at = 0;
        uint8_t kind_raw = 0;
        uint16_t clen = 0;
        const uint8_t *cbytes = NULL;
        ok = reader_id(r, &p->data.e2ee_message.message_id) &&
             reader_id(r, &p->data.e2ee_message.channel_id) &&
             reader_id(r, &p->data.e2ee_message.author_id) &&
             reader_u64(r, &sent_at) &&
             reader_u8(r, &kind_raw) && proto_msg_kind_is_known(kind_raw) &&
             reader_u64(r, &p->data.e2ee_message.parent_id) &&
             reader_u64(r, &p->data.e2ee_message.target_message_id) &&
             reader_bool(r, &p->data.e2ee_message.broadcast_to_channel) &&
             reader_bool(r, &p->data.e2ee_message.has_blob);
        if (ok) {
            p->data.e2ee_message.sent_at_ms = (int64_t)sent_at;
            p->data.e2ee_message.msg_kind = (ProtoMsgKind)kind_raw;
            ok = proto_e2ee_meta_is_valid(p->data.e2ee_message.msg_kind, p->data.e2ee_message.parent_id,
                                          p->data.e2ee_message.target_message_id,
                                          p->data.e2ee_message.broadcast_to_channel,
                                          p->data.e2ee_message.has_blob);
        }
        if (ok && p->data.e2ee_message.has_blob) {
            ok = reader_sha(r, p->data.e2ee_message.blob_sha256) &&
                 reader_u64(r, &p->data.e2ee_message.blob_size) &&
                 p->data.e2ee_message.blob_size >= 1 &&
                 p->data.e2ee_message.blob_size <= ATTACH_MAX_BYTES;
        }
        if (ok) {
            ok = reader_u16(r, &clen) && clen >= 1 && clen <= PROTO_MAX_E2EE_BYTES &&
                 reader_take(r, clen, &cbytes);
            if (ok) {
                p->data.e2ee_message.ciphertext = bytes_make(cbytes, clen);
            }
        }
        if (ok && p->data.e2ee_message.has_blob && !reader_is_done(r)) {
            ok = reader_u8(r, &p->data.e2ee_message.extra_blob_count) &&
                 p->data.e2ee_message.extra_blob_count >= 1 &&
                 p->data.e2ee_message.extra_blob_count < ATTACH_MAX_PER_MESSAGE;
            for (uint8_t i = 0; ok && i < p->data.e2ee_message.extra_blob_count; i++) {
                ok = reader_sha(r, p->data.e2ee_message.extra_blob_sha256[i]) &&
                     reader_u64(r, &p->data.e2ee_message.extra_blob_size[i]) &&
                     p->data.e2ee_message.extra_blob_size[i] >= 1 &&
                     p->data.e2ee_message.extra_blob_size[i] <= ATTACH_MAX_BYTES;
            }
        }
        break;
    }
    case PACKET_MEMBER_LEFT:
        ok = reader_id(r, &p->data.member_left.channel_id) && reader_id(r, &p->data.member_left.user_id) &&
             reader_u64(r, &p->data.member_left.by_user_id);
        break;
    case PACKET_SENDER_KEY:
        ok = reader_id(r, &p->data.sender_key.channel_id) && reader_id(r, &p->data.sender_key.sender_id) &&
             reader_sender_key_body(r, &p->data.sender_key.epoch, &p->data.sender_key.ciphertext);
        break;
    case PACKET_WORKSPACE_INFO:
        ok = reader_workspace_info(r, p);
        break;
    case PACKET_INVITE_LINK:
        ok = reader_invite_link(r, p);
        break;
    case PACKET_INVITE_LINK_LIST_DONE:
        ok = reader_u32(r, &p->data.invite_link_list_done.count);
        break;
    case PACKET_PIN_UPDATE:
    case PACKET_TYPING:
    case PACKET_READ_CURSOR:
    case PACKET_SCHEDULED_ITEM:
    case PACKET_SCHEDULED_LIST_DONE:
    case PACKET_BOOKMARK_SYNC:
        ok = reader_productivity_to_client(r, p);
        break;
    case PACKET_BACKFILL_DONE:
        ok = reader_u64(r, &p->data.backfill_done.next_channel_id) &&
             reader_u64(r, &p->data.backfill_done.next_after_id) &&
             reader_bool(r, &p->data.backfill_done.has_more) &&
             reader_u32(r, &p->data.backfill_done.channels_done) &&
             reader_u32(r, &p->data.backfill_done.total_channels) &&
             p->data.backfill_done.channels_done <= p->data.backfill_done.total_channels &&
             (p->data.backfill_done.has_more ||
              (p->data.backfill_done.next_channel_id == 0 && p->data.backfill_done.next_after_id == 0));
        break;
    default:
        if (proto_v19_owns(p->type)) {
            ok = proto_v19_decode_to_client(r, p);
        } else if (proto_v17_owns(p->type)) {
            ok = proto_v17_decode_to_client(r, p);
        } else if (proto_v15_owns(p->type)) {
            ok = proto_v15_decode_to_client(r, p);
        } else {
            ok = proto_v14_owns(p->type) && proto_v14_decode_to_client(r, p);
        }
        break;
    }
    return ok ? ERR_OK : ERR_MALFORMED_PACKET;
}

ErrCode proto_packet_decode(ByteSlice payload, ProtoDirection direction, Packet *out_packet) {
    if (out_packet == NULL || payload.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    Packet packet = {0};
    Reader reader = {.data = payload, .pos = 0};
    uint8_t type = 0;
    if (!reader_u8(&reader, &type) || !proto_type_is_allowed(type, direction)) {
        return ERR_MALFORMED_PACKET;
    }
    packet.type = (PacketType)type;
    ErrCode err = (direction == PROTO_DIR_TO_SERVER) ? proto_decode_to_server(&reader, &packet)
                                                     : proto_decode_to_client(&reader, &packet);
    if (err != ERR_OK) {
        return err;
    }
    // Trailing garbage means the peer and we disagree on the layout.
    if (!reader_is_done(&reader)) {
        return ERR_MALFORMED_PACKET;
    }
    *out_packet = packet;
    return ERR_OK;
}
