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

bool proto_name_is_valid(StrSlice name) {
    if (name.len == 0 || name.len > PROTO_MAX_NAME_BYTES) {
        return false;
    }
    return utf8_is_valid(name.ptr, name.len) && !str_has_control_chars(name, false);
}

bool proto_text_is_valid(StrSlice text) {
    if (text.len == 0 || text.len > PROTO_MAX_TEXT_BYTES) {
        return false;
    }
    return utf8_is_valid(text.ptr, text.len) && !str_has_control_chars(text, true);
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

// --- Packets ----------------------------------------------------------------

static ErrCode proto_encode_ident(StrSlice name, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (!proto_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    size_t needed = 1 + 1 + name.len;
    if (out_cap < needed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    out[0] = (uint8_t)PACKET_IDENT;
    out[1] = (uint8_t)name.len;
    memcpy(&out[2], name.ptr, name.len);
    *out_len = needed;
    return ERR_OK;
}

static ErrCode proto_encode_text(uint64_t msg_id, int64_t sent_at_ms, StrSlice text, uint8_t *out,
                                 size_t out_cap, size_t *out_len) {
    if (!proto_text_is_valid(text)) {
        return ERR_INVALID_ARG;
    }
    size_t needed = 1 + 8 + 8 + 2 + text.len;
    if (out_cap < needed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    out[0] = (uint8_t)PACKET_TEXT;
    be_put_u64(&out[1], msg_id);
    be_put_u64(&out[9], (uint64_t)sent_at_ms);
    be_put_u16(&out[17], (uint16_t)text.len);
    memcpy(&out[19], text.ptr, text.len);
    *out_len = needed;
    return ERR_OK;
}

ErrCode proto_packet_encode(const Packet *packet, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (packet == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    switch (packet->type) {
    case PACKET_IDENT:
        return proto_encode_ident(packet->data.ident.name, out, out_cap, out_len);
    case PACKET_TEXT:
        return proto_encode_text(packet->data.text.msg_id, packet->data.text.sent_at_ms,
                                 packet->data.text.text, out, out_cap, out_len);
    }
    return ERR_INVALID_ARG;
}

static ErrCode proto_decode_ident(Reader *r, Packet *out_packet) {
    uint8_t name_len = 0;
    const uint8_t *name = NULL;
    if (!reader_u8(r, &name_len) || !reader_take(r, name_len, &name)) {
        return ERR_MALFORMED_PACKET;
    }
    StrSlice slice = str_make((const char *)name, name_len);
    if (!utf8_is_valid(slice.ptr, slice.len)) {
        return ERR_INVALID_UTF8;
    }
    if (!proto_name_is_valid(slice)) {
        return ERR_MALFORMED_PACKET;
    }
    out_packet->type = PACKET_IDENT;
    out_packet->data.ident.name = slice;
    return ERR_OK;
}

static ErrCode proto_decode_text(Reader *r, Packet *out_packet) {
    uint64_t msg_id = 0;
    uint64_t sent_at = 0;
    uint16_t text_len = 0;
    const uint8_t *text = NULL;
    if (!reader_u64(r, &msg_id) || !reader_u64(r, &sent_at) || !reader_u16(r, &text_len)) {
        return ERR_MALFORMED_PACKET;
    }
    if (text_len == 0 || text_len > PROTO_MAX_TEXT_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    if (!reader_take(r, text_len, &text)) {
        return ERR_MALFORMED_PACKET;
    }
    StrSlice slice = str_make((const char *)text, text_len);
    if (!utf8_is_valid(slice.ptr, slice.len)) {
        return ERR_INVALID_UTF8;
    }
    if (!proto_text_is_valid(slice)) {
        return ERR_MALFORMED_PACKET;
    }
    out_packet->type = PACKET_TEXT;
    out_packet->data.text.msg_id = msg_id;
    out_packet->data.text.sent_at_ms = (int64_t)sent_at;
    out_packet->data.text.text = slice;
    return ERR_OK;
}

ErrCode proto_packet_decode(ByteSlice payload, Packet *out_packet) {
    if (out_packet == NULL || payload.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    Packet packet = {0};
    Reader reader = {.data = payload, .pos = 0};
    uint8_t type = 0;
    if (!reader_u8(&reader, &type)) {
        return ERR_MALFORMED_PACKET;
    }
    ErrCode err = ERR_MALFORMED_PACKET;
    if (type == PACKET_IDENT) {
        err = proto_decode_ident(&reader, &packet);
    } else if (type == PACKET_TEXT) {
        err = proto_decode_text(&reader, &packet);
    }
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
