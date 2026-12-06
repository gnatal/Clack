#include "net/protocol.h"

#include <string.h>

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

// Bounds-checked sequential reader: every read verifies the remaining length,
// so a short or lying payload can never cause an out-of-bounds access.
typedef struct {
    ByteSlice data;
    size_t pos;
} Reader;

static bool reader_take(Reader *r, size_t count, const uint8_t **out) {
    if (count > r->data.len - r->pos) {
        return false;
    }
    *out = &r->data.ptr[r->pos];
    r->pos += count;
    return true;
}

static bool reader_u8(Reader *r, uint8_t *out) {
    const uint8_t *p = NULL;
    if (!reader_take(r, 1, &p)) {
        return false;
    }
    *out = p[0];
    return true;
}

static bool reader_u16(Reader *r, uint16_t *out) {
    const uint8_t *p = NULL;
    if (!reader_take(r, 2, &p)) {
        return false;
    }
    *out = (uint16_t)(((unsigned)p[0] << 8) | p[1]);
    return true;
}

static bool reader_u64(Reader *r, uint64_t *out) {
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

ErrCode proto_error_to_err(ProtoError code) {
    switch (code) {
    case PROTO_ERR_NAME_TAKEN:     return ERR_NAME_TAKEN;
    case PROTO_ERR_AUTH_FAILED:    return ERR_AUTH_FAILED;
    case PROTO_ERR_FORBIDDEN:      return ERR_FORBIDDEN;
    case PROTO_ERR_NO_SUCH_USER:   return ERR_NOT_FOUND;
    case PROTO_ERR_CHANNEL_EXISTS: return ERR_ALREADY_EXISTS;
    case PROTO_ERR_RATE_LIMITED:   return ERR_RATE_LIMITED;
    case PROTO_ERR_LIMIT_REACHED:  return ERR_LIMIT_REACHED;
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
    default:                 return PROTO_ERR_FORBIDDEN;
    }
}

static bool proto_error_is_known(uint8_t code) {
    return code >= (uint8_t)PROTO_ERR_NAME_TAKEN && code <= (uint8_t)PROTO_ERR_LIMIT_REACHED;
}

// --- Frames -----------------------------------------------------------------

ErrCode proto_frame_parse(ByteSlice buffer, ByteSlice *out_payload, size_t *out_consumed) {
    if (out_payload == NULL || out_consumed == NULL || (buffer.ptr == NULL && buffer.len > 0)) {
        return ERR_INVALID_ARG;
    }
    *out_consumed = 0;
    if (buffer.len < PROTO_FRAME_HEADER_BYTES) {
        return ERR_OK;
    }
    // Validate the declared length before waiting for (or buffering) the body.
    uint32_t declared = be_get_u32(buffer.ptr);
    if (declared == 0) {
        return ERR_FRAME_EMPTY;
    }
    if (declared > PROTO_MAX_FRAME_BYTES) {
        return ERR_FRAME_TOO_LARGE;
    }
    size_t total = PROTO_FRAME_HEADER_BYTES + (size_t)declared;
    if (buffer.len < total) {
        return ERR_OK;
    }
    *out_payload = bytes_make(&buffer.ptr[PROTO_FRAME_HEADER_BYTES], declared);
    *out_consumed = total;
    return ERR_OK;
}

ErrCode proto_frame_write_header(size_t payload_len, uint8_t out_header[PROTO_FRAME_HEADER_BYTES]) {
    if (out_header == NULL || payload_len == 0) {
        return ERR_INVALID_ARG;
    }
    if (payload_len > PROTO_MAX_FRAME_BYTES) {
        return ERR_FRAME_TOO_LARGE;
    }
    be_put_u32(out_header, (uint32_t)payload_len);
    return ERR_OK;
}

// --- Handshake --------------------------------------------------------------

ErrCode proto_hello_encode(const uint8_t key[PROTO_KEY_BYTES], uint8_t *out, size_t out_cap,
                           size_t *out_len) {
    if (key == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < PROTO_HELLO_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    memcpy(out, PROTO_MAGIC, sizeof(PROTO_MAGIC));
    out[4] = (uint8_t)PROTO_VERSION;
    memcpy(&out[5], key, PROTO_KEY_BYTES);
    *out_len = PROTO_HELLO_BYTES;
    return ERR_OK;
}

ErrCode proto_hello_decode(ByteSlice payload, uint8_t out_key[PROTO_KEY_BYTES]) {
    if (out_key == NULL || payload.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    if (payload.len != PROTO_HELLO_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    if (memcmp(payload.ptr, PROTO_MAGIC, sizeof(PROTO_MAGIC)) != 0) {
        return ERR_MALFORMED_PACKET;
    }
    if (payload.ptr[4] != PROTO_VERSION) {
        return ERR_UNSUPPORTED_VERSION;
    }
    memcpy(out_key, &payload.ptr[5], PROTO_KEY_BYTES);
    return ERR_OK;
}

// --- Packets: writer --------------------------------------------------------

// Bounds-checked sequential writer. A write that would overflow sets
// `has_overflowed` and writes nothing, so encoders can emit every field and
// check once at the end.
typedef struct {
    uint8_t *out;
    size_t cap;
    size_t pos;
    bool has_overflowed;
} Writer;

static uint8_t *writer_claim(Writer *w, size_t count) {
    if (w->has_overflowed || count > w->cap - w->pos) {
        w->has_overflowed = true;
        return NULL;
    }
    uint8_t *slot = &w->out[w->pos];
    w->pos += count;
    return slot;
}

static void writer_u8(Writer *w, uint8_t value) {
    uint8_t *slot = writer_claim(w, 1);
    if (slot != NULL) {
        slot[0] = value;
    }
}

static void writer_u16(Writer *w, uint16_t value) {
    uint8_t *slot = writer_claim(w, 2);
    if (slot != NULL) {
        be_put_u16(slot, value);
    }
}

static void writer_u64(Writer *w, uint64_t value) {
    uint8_t *slot = writer_claim(w, 8);
    if (slot != NULL) {
        be_put_u64(slot, value);
    }
}

static void writer_bytes(Writer *w, const void *data, size_t len) {
    uint8_t *slot = writer_claim(w, len);
    if (slot != NULL && len > 0) {
        memcpy(slot, data, len);
    }
}

// Names are length-prefixed with one byte (callers validated len <= 32).
static void writer_name(Writer *w, StrSlice name) {
    writer_u8(w, (uint8_t)name.len);
    writer_bytes(w, name.ptr, name.len);
}

static void writer_token(Writer *w, bool has_token, const uint8_t token[PROTO_TOKEN_BYTES]) {
    writer_u8(w, has_token ? 1u : 0u);
    if (has_token) {
        writer_bytes(w, token, PROTO_TOKEN_BYTES);
    }
}

// --- Packets: encoding ------------------------------------------------------

// Checks the semantic rules (valid names, non-zero ids, text bounds) before
// anything is written, so we never emit a packet our own decoder would reject.
static bool proto_packet_is_encodable(const Packet *p) {
    switch (p->type) {
    case PACKET_AUTH:           return proto_user_name_is_valid(p->data.auth.name);
    case PACKET_CREATE_CHANNEL: return proto_channel_name_is_valid(p->data.create_channel.name);
    case PACKET_INVITE:
        return p->data.invite.channel_id != 0 && proto_user_name_is_valid(p->data.invite.user_name);
    case PACKET_SEND_TEXT:
        return p->data.send_text.channel_id != 0 && proto_text_is_valid(p->data.send_text.text);
    case PACKET_SYNC:           return p->data.sync.channel_id != 0;
    case PACKET_WELCOME:        return p->data.welcome.user_id != 0;
    case PACKET_USER:
        return p->data.user.user_id != 0 && proto_user_name_is_valid(p->data.user.name);
    case PACKET_CHANNEL:
        return p->data.channel.channel_id != 0 && proto_channel_name_is_valid(p->data.channel.name);
    case PACKET_MEMBER:
        return p->data.member.channel_id != 0 && p->data.member.user_id != 0;
    case PACKET_MESSAGE:
        return p->data.message.message_id != 0 && p->data.message.channel_id != 0 &&
               p->data.message.author_id != 0 && proto_text_is_valid(p->data.message.text);
    case PACKET_SYNC_DONE:      return p->data.sync_done.channel_id != 0;
    case PACKET_ERROR:          return proto_error_is_known((uint8_t)p->data.error.code);
    }
    return false;
}

static void proto_write_body(Writer *w, const Packet *p) {
    switch (p->type) {
    case PACKET_AUTH:
        writer_name(w, p->data.auth.name);
        writer_token(w, p->data.auth.has_token, p->data.auth.token);
        break;
    case PACKET_CREATE_CHANNEL:
        writer_name(w, p->data.create_channel.name);
        break;
    case PACKET_INVITE:
        writer_u64(w, p->data.invite.channel_id);
        writer_name(w, p->data.invite.user_name);
        break;
    case PACKET_SEND_TEXT:
        writer_u64(w, p->data.send_text.channel_id);
        writer_u16(w, (uint16_t)p->data.send_text.text.len);
        writer_bytes(w, p->data.send_text.text.ptr, p->data.send_text.text.len);
        break;
    case PACKET_SYNC:
        writer_u64(w, p->data.sync.channel_id);
        writer_u64(w, p->data.sync.after_id);
        break;
    case PACKET_WELCOME:
        writer_u64(w, p->data.welcome.user_id);
        writer_token(w, p->data.welcome.has_token, p->data.welcome.token);
        break;
    case PACKET_USER:
        writer_u64(w, p->data.user.user_id);
        writer_u8(w, p->data.user.is_online ? 1u : 0u);
        writer_name(w, p->data.user.name);
        break;
    case PACKET_CHANNEL:
        writer_u64(w, p->data.channel.channel_id);
        writer_name(w, p->data.channel.name);
        break;
    case PACKET_MEMBER:
        writer_u64(w, p->data.member.channel_id);
        writer_u64(w, p->data.member.user_id);
        break;
    case PACKET_MESSAGE:
        writer_u64(w, p->data.message.message_id);
        writer_u64(w, p->data.message.channel_id);
        writer_u64(w, p->data.message.author_id);
        writer_u64(w, (uint64_t)p->data.message.sent_at_ms);
        writer_u16(w, (uint16_t)p->data.message.text.len);
        writer_bytes(w, p->data.message.text.ptr, p->data.message.text.len);
        break;
    case PACKET_SYNC_DONE:
        writer_u64(w, p->data.sync_done.channel_id);
        writer_u64(w, p->data.sync_done.up_to_id);
        writer_u8(w, p->data.sync_done.has_more ? 1u : 0u);
        break;
    case PACKET_ERROR:
        writer_u8(w, (uint8_t)p->data.error.code);
        writer_u64(w, p->data.error.channel_id);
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

static bool reader_bool(Reader *r, bool *out) {
    uint8_t value = 0;
    if (!reader_u8(r, &value) || value > 1) {
        return false;  // Only 0 and 1 are legal: no "truthy" garbage.
    }
    *out = (value == 1);
    return true;
}

static bool reader_id(Reader *r, uint64_t *out) {
    return reader_u64(r, out) && *out != 0;
}

static bool reader_name(Reader *r, StrSlice *out) {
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

static bool proto_type_is_allowed(uint8_t type, ProtoDirection direction) {
    bool is_to_server = type >= (uint8_t)PACKET_AUTH && type <= (uint8_t)PACKET_SYNC;
    bool is_to_client = type >= (uint8_t)PACKET_WELCOME && type <= (uint8_t)PACKET_ERROR;
    return (direction == PROTO_DIR_TO_SERVER) ? is_to_server : is_to_client;
}

static ErrCode proto_decode_to_server(Reader *r, Packet *p) {
    bool ok = false;
    switch (p->type) {
    case PACKET_AUTH:
        ok = reader_name(r, &p->data.auth.name) && proto_user_name_is_valid(p->data.auth.name) &&
             reader_token(r, &p->data.auth.has_token, p->data.auth.token);
        break;
    case PACKET_CREATE_CHANNEL:
        ok = reader_name(r, &p->data.create_channel.name) &&
             proto_channel_name_is_valid(p->data.create_channel.name);
        break;
    case PACKET_INVITE:
        ok = reader_id(r, &p->data.invite.channel_id) && reader_name(r, &p->data.invite.user_name) &&
             proto_user_name_is_valid(p->data.invite.user_name);
        break;
    case PACKET_SEND_TEXT:
        if (!reader_id(r, &p->data.send_text.channel_id)) {
            return ERR_MALFORMED_PACKET;
        }
        return reader_text(r, &p->data.send_text.text);
    case PACKET_SYNC:
        ok = reader_id(r, &p->data.sync.channel_id) && reader_u64(r, &p->data.sync.after_id);
        break;
    default:
        break;
    }
    return ok ? ERR_OK : ERR_MALFORMED_PACKET;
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
    return reader_text(r, &p->data.message.text);
}

static ErrCode proto_decode_to_client(Reader *r, Packet *p) {
    bool ok = false;
    switch (p->type) {
    case PACKET_WELCOME:
        ok = reader_id(r, &p->data.welcome.user_id) &&
             reader_token(r, &p->data.welcome.has_token, p->data.welcome.token);
        break;
    case PACKET_USER:
        ok = reader_id(r, &p->data.user.user_id) && reader_bool(r, &p->data.user.is_online) &&
             reader_name(r, &p->data.user.name) && proto_user_name_is_valid(p->data.user.name);
        break;
    case PACKET_CHANNEL:
        ok = reader_id(r, &p->data.channel.channel_id) && reader_name(r, &p->data.channel.name) &&
             proto_channel_name_is_valid(p->data.channel.name);
        break;
    case PACKET_MEMBER:
        ok = reader_id(r, &p->data.member.channel_id) && reader_id(r, &p->data.member.user_id);
        break;
    case PACKET_MESSAGE:
        return proto_decode_message(r, p);
    case PACKET_SYNC_DONE:
        ok = reader_id(r, &p->data.sync_done.channel_id) && reader_u64(r, &p->data.sync_done.up_to_id) &&
             reader_bool(r, &p->data.sync_done.has_more);
        break;
    case PACKET_ERROR:
        ok = proto_decode_error_body(r, p);
        break;
    default:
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
