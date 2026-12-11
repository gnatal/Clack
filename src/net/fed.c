// Part 16: signed hub-to-hub envelopes (see fed.h).

#include "net/fed.h"

#include <string.h>

#include "crypto/crypto.h"
#include "net/protocol_internal.h"

// ===========================================================================
// Bodies
// ===========================================================================

static bool fed_hello_is_valid(StrSlice label, StrSlice channel_name) {
    return proto_peer_label_is_valid(label) && proto_channel_name_is_valid(channel_name);
}

// True when the body fields are in range: what seal refuses and open rejects.
static bool fed_body_is_valid(const FedEnvelope *env) {
    switch (env->type) {
    case FED_HELLO:
        return fed_hello_is_valid(env->body.hello.label, env->body.hello.channel_name);
    case FED_USER:
        return env->body.user.global_id != 0 && proto_user_name_is_valid(env->body.user.name);
    case FED_MEMBER:
        return env->body.member.crypto_id != 0 && env->body.member.global_id != 0;
    case FED_MESSAGE:
        return env->body.message.crypto_id != 0 && env->body.message.sender_global_id != 0 &&
               env->body.message.relay_id != 0 && env->body.message.ciphertext.len >= 1u &&
               env->body.message.ciphertext.len <= PROTO_MAX_E2EE_BYTES;
    case FED_SENDER_KEY:
        return env->body.sender_key.crypto_id != 0 && env->body.sender_key.sender_global_id != 0 &&
               env->body.sender_key.recipient_global_id != 0 && env->body.sender_key.epoch != 0 &&
               env->body.sender_key.ciphertext.len >= 1u &&
               env->body.sender_key.ciphertext.len <= PROTO_MAX_SENDER_KEY_BYTES;
    }
    return false;
}

static void fed_write_body(Writer *w, const FedEnvelope *env) {
    switch (env->type) {
    case FED_HELLO:
        writer_short_text(w, env->body.hello.label);
        writer_name(w, env->body.hello.channel_name);
        break;
    case FED_USER:
        writer_u64(w, env->body.user.global_id);
        writer_name(w, env->body.user.name);
        writer_u8(w, env->body.user.has_e2ee_key ? 1u : 0u);
        if (env->body.user.has_e2ee_key) {
            writer_bytes(w, &env->body.user.e2ee_key, sizeof(env->body.user.e2ee_key));
        }
        break;
    case FED_MEMBER:
        writer_u64(w, env->body.member.crypto_id);
        writer_u64(w, env->body.member.global_id);
        writer_u8(w, env->body.member.is_member ? 1u : 0u);
        break;
    case FED_MESSAGE:
        writer_u64(w, env->body.message.crypto_id);
        writer_u64(w, env->body.message.sender_global_id);
        writer_u64(w, env->body.message.relay_id);
        writer_u16(w, (uint16_t)env->body.message.ciphertext.len);
        writer_bytes(w, env->body.message.ciphertext.ptr, env->body.message.ciphertext.len);
        break;
    case FED_SENDER_KEY:
        writer_u64(w, env->body.sender_key.crypto_id);
        writer_u64(w, env->body.sender_key.sender_global_id);
        writer_u64(w, env->body.sender_key.recipient_global_id);
        writer_u32(w, env->body.sender_key.epoch);
        writer_u16(w, (uint16_t)env->body.sender_key.ciphertext.len);
        writer_bytes(w, env->body.sender_key.ciphertext.ptr, env->body.sender_key.ciphertext.len);
        break;
    }
}

static bool fed_read_blob(Reader *r, size_t max_len, ByteSlice *out) {
    uint16_t len = 0;
    const uint8_t *bytes = NULL;
    if (!reader_u16(r, &len) || len == 0 || len > max_len || !reader_take(r, len, &bytes)) {
        return false;
    }
    *out = bytes_make(bytes, len);
    return true;
}

static bool fed_read_user(Reader *r, FedEnvelope *env) {
    if (!reader_id(r, &env->body.user.global_id) || !reader_name(r, &env->body.user.name) ||
        !reader_bool(r, &env->body.user.has_e2ee_key)) {
        return false;
    }
    if (env->body.user.has_e2ee_key) {
        return reader_fixed_bytes(r, (uint8_t *)&env->body.user.e2ee_key, sizeof(env->body.user.e2ee_key));
    }
    return true;
}

static bool fed_read_body(Reader *r, FedEnvelope *env) {
    switch (env->type) {
    case FED_HELLO:
        return reader_short_text(r, PROTO_MAX_PEER_LABEL_BYTES, &env->body.hello.label) &&
               reader_name(r, &env->body.hello.channel_name);
    case FED_USER:
        return fed_read_user(r, env);
    case FED_MEMBER:
        return reader_id(r, &env->body.member.crypto_id) && reader_id(r, &env->body.member.global_id) &&
               reader_bool(r, &env->body.member.is_member);
    case FED_MESSAGE:
        return reader_id(r, &env->body.message.crypto_id) && reader_id(r, &env->body.message.sender_global_id) &&
               reader_id(r, &env->body.message.relay_id) &&
               fed_read_blob(r, PROTO_MAX_E2EE_BYTES, &env->body.message.ciphertext);
    case FED_SENDER_KEY:
        return reader_id(r, &env->body.sender_key.crypto_id) &&
               reader_id(r, &env->body.sender_key.sender_global_id) &&
               reader_id(r, &env->body.sender_key.recipient_global_id) &&
               reader_u32(r, &env->body.sender_key.epoch) &&
               fed_read_blob(r, PROTO_MAX_SENDER_KEY_BYTES, &env->body.sender_key.ciphertext);
    }
    return false;
}

static bool fed_type_is_known(uint8_t type) {
    return type >= (uint8_t)FED_HELLO && type <= (uint8_t)FED_SENDER_KEY;
}

// ===========================================================================
// Envelope
// ===========================================================================

ErrCode fed_envelope_seal(const FedEnvelope *env, const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], uint8_t *out,
                          size_t cap, size_t *out_len) {
    if (env == NULL || secret == NULL || out == NULL || out_len == NULL || !fed_type_is_known((uint8_t)env->type) ||
        env->seq == 0 || env->sent_at_ms < 0 || !fed_body_is_valid(env)) {
        return ERR_INVALID_ARG;
    }
    if (cap > PROTO_MAX_FED_BYTES) {
        cap = PROTO_MAX_FED_BYTES;  // Never produce what PACKET_FED cannot carry.
    }
    Writer w = {.out = out, .cap = cap};
    writer_u8(&w, FED_VERSION);
    writer_u8(&w, (uint8_t)env->type);
    writer_bytes(&w, env->from_hub, FED_HUB_KEY_BYTES);
    writer_bytes(&w, env->to_hub, FED_HUB_KEY_BYTES);
    writer_u64(&w, env->seq);
    writer_u64(&w, (uint64_t)env->sent_at_ms);
    size_t body_len_at = w.pos;
    writer_u16(&w, 0);  // Patched below.
    size_t body_start = w.pos;
    fed_write_body(&w, env);
    size_t body_len = w.pos - body_start;
    if (w.has_overflowed || body_len > FED_MAX_BODY_BYTES || w.pos + AUTH_SIGNATURE_BYTES > cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    out[body_len_at] = (uint8_t)(body_len >> 8);
    out[body_len_at + 1u] = (uint8_t)(body_len & 0xFFu);
    auth_fed_sign(secret, out, w.pos, out + w.pos);
    *out_len = w.pos + AUTH_SIGNATURE_BYTES;
    return ERR_OK;
}

typedef struct {
    FedEnvelope env;
    size_t signed_len;
    ByteSlice body;
} FedFrame;

// Framing only: fixed header, exact body length, signature at the end.
static bool fed_parse_frame(ByteSlice wire, FedFrame *frame) {
    Reader r = {.data = wire};
    uint8_t version = 0;
    uint8_t type = 0;
    uint16_t body_len = 0;
    const uint8_t *body = NULL;
    if (!reader_u8(&r, &version) || version != FED_VERSION || !reader_u8(&r, &type) || !fed_type_is_known(type) ||
        !reader_fixed_bytes(&r, frame->env.from_hub, FED_HUB_KEY_BYTES) ||
        !reader_fixed_bytes(&r, frame->env.to_hub, FED_HUB_KEY_BYTES) || !reader_id(&r, &frame->env.seq) ||
        !reader_time_ms(&r, &frame->env.sent_at_ms) || !reader_u16(&r, &body_len) ||
        !reader_take(&r, body_len, &body)) {
        return false;
    }
    frame->env.type = (FedType)type;
    frame->signed_len = r.pos;
    frame->body = bytes_make(body, body_len);
    return wire.len - r.pos == AUTH_SIGNATURE_BYTES;
}

static bool fed_time_is_fresh(int64_t sent_at_ms, int64_t now_wall_ms) {
    int64_t skew = (sent_at_ms > now_wall_ms) ? sent_at_ms - now_wall_ms : now_wall_ms - sent_at_ms;
    return skew <= FED_MAX_SKEW_MS;
}

ErrCode fed_envelope_open(ByteSlice wire, const uint8_t expected_from[FED_HUB_KEY_BYTES],
                          const uint8_t self[FED_HUB_KEY_BYTES], uint64_t last_seq, int64_t now_wall_ms,
                          FedEnvelope *out) {
    if (wire.ptr == NULL || expected_from == NULL || self == NULL || out == NULL || wire.len > PROTO_MAX_FED_BYTES) {
        return ERR_INVALID_ARG;
    }
    FedFrame frame = {0};
    if (!fed_parse_frame(wire, &frame)) {
        return ERR_MALFORMED_PACKET;
    }
    // Who signed it is checked before anything else is believed.
    if (!crypto_bytes_equal(frame.env.from_hub, expected_from, FED_HUB_KEY_BYTES) ||
        !auth_fed_verify(expected_from, wire.ptr, frame.signed_len, wire.ptr + frame.signed_len)) {
        return ERR_CRYPTO;
    }
    if (!crypto_bytes_equal(frame.env.to_hub, self, FED_HUB_KEY_BYTES)) {
        return ERR_CRYPTO;  // Meant for another hub: never reflected or relayed.
    }
    if (frame.env.seq <= last_seq || !fed_time_is_fresh(frame.env.sent_at_ms, now_wall_ms)) {
        return ERR_INTEGRITY;
    }
    Reader body = {.data = frame.body};
    if (!fed_read_body(&body, &frame.env) || body.pos != frame.body.len || !fed_body_is_valid(&frame.env)) {
        return ERR_MALFORMED_PACKET;
    }
    *out = frame.env;
    return ERR_OK;
}
