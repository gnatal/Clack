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

static bool fed_emoji_is_valid(StrSlice s) {
    return s.len >= 1u && s.len <= FED_MAX_EMOJI_BYTES && utf8_is_valid(s.ptr, s.len) &&
           !str_has_control_chars(s, false);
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
    case FED_THREAD_REPLY:
        return env->body.thread_reply.crypto_id != 0 && env->body.thread_reply.sender_global_id != 0 &&
               env->body.thread_reply.relay_id != 0 && env->body.thread_reply.parent_relay_id != 0 &&
               env->body.thread_reply.ciphertext.len >= 1u &&
               env->body.thread_reply.ciphertext.len <= PROTO_MAX_E2EE_BYTES;
    case FED_EDIT:
        return env->body.edit.crypto_id != 0 && env->body.edit.sender_global_id != 0 &&
               env->body.edit.target_relay_id != 0 && env->body.edit.ciphertext.len >= 1u &&
               env->body.edit.ciphertext.len <= PROTO_MAX_E2EE_BYTES;
    case FED_DELETE:
        return env->body.del.crypto_id != 0 && env->body.del.sender_global_id != 0 &&
               env->body.del.target_relay_id != 0;
    case FED_REACTION:
        return env->body.reaction.crypto_id != 0 && env->body.reaction.sender_global_id != 0 &&
               env->body.reaction.target_relay_id != 0 && fed_emoji_is_valid(env->body.reaction.emoji);
    case FED_ATTACHMENT:
        return env->body.attachment.crypto_id != 0 && env->body.attachment.sender_global_id != 0 &&
               env->body.attachment.relay_id != 0 && env->body.attachment.size_bytes > 0 &&
               env->body.attachment.ciphertext.len >= 1u &&
               env->body.attachment.ciphertext.len <= PROTO_MAX_E2EE_BYTES;
    case FED_DOC_OP:
        return env->body.doc_op.crypto_id != 0 && env->body.doc_op.sender_global_id != 0 &&
               env->body.doc_op.doc_id != 0 && env->body.doc_op.ciphertext.len >= 1u &&
               env->body.doc_op.ciphertext.len <= PROTO_MAX_DOC_OP_BYTES;
    case FED_KEY_ROTATE:
        return env->body.key_rotate.global_id != 0 && env->body.key_rotate.rotated_at_ms >= 0;
    case FED_CHANNEL_SYNC:
        return env->body.channel_sync.crypto_id != 0 &&
               proto_channel_name_is_valid(env->body.channel_sync.channel_name) &&
               env->body.channel_sync.history_scope <= (uint8_t)FED_HISTORY_SINCE &&
               env->body.channel_sync.history_since_ms >= 0;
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
    case FED_THREAD_REPLY:
        writer_u64(w, env->body.thread_reply.crypto_id);
        writer_u64(w, env->body.thread_reply.sender_global_id);
        writer_u64(w, env->body.thread_reply.relay_id);
        writer_u64(w, env->body.thread_reply.parent_relay_id);
        writer_u16(w, (uint16_t)env->body.thread_reply.ciphertext.len);
        writer_bytes(w, env->body.thread_reply.ciphertext.ptr, env->body.thread_reply.ciphertext.len);
        break;
    case FED_EDIT:
        writer_u64(w, env->body.edit.crypto_id);
        writer_u64(w, env->body.edit.sender_global_id);
        writer_u64(w, env->body.edit.target_relay_id);
        writer_u16(w, (uint16_t)env->body.edit.ciphertext.len);
        writer_bytes(w, env->body.edit.ciphertext.ptr, env->body.edit.ciphertext.len);
        break;
    case FED_DELETE:
        writer_u64(w, env->body.del.crypto_id);
        writer_u64(w, env->body.del.sender_global_id);
        writer_u64(w, env->body.del.target_relay_id);
        break;
    case FED_REACTION:
        writer_u64(w, env->body.reaction.crypto_id);
        writer_u64(w, env->body.reaction.sender_global_id);
        writer_u64(w, env->body.reaction.target_relay_id);
        writer_u8(w, env->body.reaction.is_add ? 1u : 0u);
        writer_short_text(w, env->body.reaction.emoji);
        break;
    case FED_ATTACHMENT:
        writer_u64(w, env->body.attachment.crypto_id);
        writer_u64(w, env->body.attachment.sender_global_id);
        writer_u64(w, env->body.attachment.relay_id);
        writer_bytes(w, env->body.attachment.sha256, 32u);
        writer_u64(w, env->body.attachment.size_bytes);
        writer_u16(w, (uint16_t)env->body.attachment.ciphertext.len);
        writer_bytes(w, env->body.attachment.ciphertext.ptr, env->body.attachment.ciphertext.len);
        break;
    case FED_DOC_OP:
        writer_u64(w, env->body.doc_op.crypto_id);
        writer_u64(w, env->body.doc_op.sender_global_id);
        writer_u64(w, env->body.doc_op.doc_id);
        writer_u8(w, env->body.doc_op.doc_kind);
        writer_u64(w, env->body.doc_op.seq);
        writer_u16(w, (uint16_t)env->body.doc_op.ciphertext.len);
        writer_bytes(w, env->body.doc_op.ciphertext.ptr, env->body.doc_op.ciphertext.len);
        break;
    case FED_KEY_ROTATE:
        writer_u64(w, env->body.key_rotate.global_id);
        writer_bytes(w, &env->body.key_rotate.e2ee_key, sizeof(env->body.key_rotate.e2ee_key));
        writer_u64(w, (uint64_t)env->body.key_rotate.rotated_at_ms);
        break;
    case FED_CHANNEL_SYNC:
        writer_u64(w, env->body.channel_sync.crypto_id);
        writer_name(w, env->body.channel_sync.channel_name);
        writer_u8(w, env->body.channel_sync.history_scope);
        writer_u64(w, (uint64_t)env->body.channel_sync.history_since_ms);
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
    case FED_THREAD_REPLY:
        return reader_id(r, &env->body.thread_reply.crypto_id) &&
               reader_id(r, &env->body.thread_reply.sender_global_id) &&
               reader_id(r, &env->body.thread_reply.relay_id) &&
               reader_id(r, &env->body.thread_reply.parent_relay_id) &&
               fed_read_blob(r, PROTO_MAX_E2EE_BYTES, &env->body.thread_reply.ciphertext);
    case FED_EDIT:
        return reader_id(r, &env->body.edit.crypto_id) && reader_id(r, &env->body.edit.sender_global_id) &&
               reader_id(r, &env->body.edit.target_relay_id) &&
               fed_read_blob(r, PROTO_MAX_E2EE_BYTES, &env->body.edit.ciphertext);
    case FED_DELETE:
        return reader_id(r, &env->body.del.crypto_id) && reader_id(r, &env->body.del.sender_global_id) &&
               reader_id(r, &env->body.del.target_relay_id);
    case FED_REACTION:
        return reader_id(r, &env->body.reaction.crypto_id) &&
               reader_id(r, &env->body.reaction.sender_global_id) &&
               reader_id(r, &env->body.reaction.target_relay_id) &&
               reader_bool(r, &env->body.reaction.is_add) &&
               reader_short_text(r, FED_MAX_EMOJI_BYTES, &env->body.reaction.emoji);
    case FED_ATTACHMENT:
        return reader_id(r, &env->body.attachment.crypto_id) &&
               reader_id(r, &env->body.attachment.sender_global_id) &&
               reader_id(r, &env->body.attachment.relay_id) &&
               reader_fixed_bytes(r, env->body.attachment.sha256, 32u) &&
               reader_u64(r, &env->body.attachment.size_bytes) &&
               fed_read_blob(r, PROTO_MAX_E2EE_BYTES, &env->body.attachment.ciphertext);
    case FED_DOC_OP:
        return reader_id(r, &env->body.doc_op.crypto_id) &&
               reader_id(r, &env->body.doc_op.sender_global_id) &&
               reader_id(r, &env->body.doc_op.doc_id) &&
               reader_u8(r, &env->body.doc_op.doc_kind) &&
               reader_u64(r, &env->body.doc_op.seq) &&
               fed_read_blob(r, PROTO_MAX_DOC_OP_BYTES, &env->body.doc_op.ciphertext);
    case FED_KEY_ROTATE:
        return reader_id(r, &env->body.key_rotate.global_id) &&
               reader_fixed_bytes(r, (uint8_t *)&env->body.key_rotate.e2ee_key, sizeof(env->body.key_rotate.e2ee_key)) &&
               reader_time_ms(r, &env->body.key_rotate.rotated_at_ms);
    case FED_CHANNEL_SYNC:
        return reader_id(r, &env->body.channel_sync.crypto_id) &&
               reader_name(r, &env->body.channel_sync.channel_name) &&
               reader_u8(r, &env->body.channel_sync.history_scope) &&
               reader_time_ms(r, &env->body.channel_sync.history_since_ms);
    }
    return false;
}

static bool fed_type_is_known(uint8_t type) {
    return type >= (uint8_t)FED_HELLO && type <= (uint8_t)FED_CHANNEL_SYNC;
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
