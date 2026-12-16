#ifndef CLACK_NET_FED_H
#define CLACK_NET_FED_H

// Part 16: hub-to-hub federation envelopes (the body of PACKET_FED).
//
// Two hub operators pin each other's hub identity key (Ed25519). Every
// envelope is signed by the sending hub and names the receiving hub, so it
// cannot be forged by anyone else, reflected back, or replayed to a third
// hub. Each direction of a link carries strictly increasing sequence
// numbers (a replayed envelope is refused) and a send time within
// FED_MAX_SKEW_MS of the receiver's clock.
//
// Messages stay end-to-end encrypted: hubs relay the members' Sender Key
// ciphertexts unchanged; they only translate ids. Inside a shared channel
// everyone binds the channel's crypto_id and the members' global ids.
//
// Wire form, big-endian:
//   u8 version (1), u8 type, u8[32] from hub, u8[32] to hub, u64 seq,
//   i64 sent_at_ms (wall clock), u16 body length, body, u8[64] signature
//   over everything before it (auth_fed_sign).
// Bodies:
//   HELLO      short text peer label (the sender's), name channel name
//   USER       u64 global_id, name local user name, u8 has_key, [bundle]
//   MEMBER     u64 crypto_id, u64 global_id, u8 is_member
//   MESSAGE    u64 crypto_id, u64 sender global_id, u64 relay id,
//              u16 length, E2EE ciphertext (a top-level post)
//   SENDER_KEY u64 crypto_id, u64 sender global_id, u64 recipient
//              global_id, u32 epoch, u16 length, sealed Sender Key

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/auth.h"
#include "crypto/e2ee.h"
#include "net/protocol.h"

#define FED_VERSION          1u
#define FED_HUB_KEY_BYTES    AUTH_IDENTITY_PUBLIC_BYTES
#define FED_HEADER_BYTES     (1u + 1u + 32u + 32u + 8u + 8u + 2u)
#define FED_MAX_BODY_BYTES   (PROTO_MAX_FED_BYTES - FED_HEADER_BYTES - AUTH_SIGNATURE_BYTES)
#define FED_MAX_SKEW_MS      (5 * 60 * 1000)
#define FED_MAX_EMOJI_BYTES  32u

// Part 20: history scope when sharing a channel that already has history.
typedef enum {
    FED_HISTORY_NEW_ONLY = 0,  // Only messages posted after federation starts.
    FED_HISTORY_SINCE    = 1,  // Messages since history_since_ms (if permitted).
} FedHistoryScope;

typedef enum {
    FED_HELLO        = 1,
    FED_USER         = 2,
    FED_MEMBER       = 3,
    FED_MESSAGE      = 4,
    FED_SENDER_KEY   = 5,
    // Part 20 (v18): full federation parity.
    FED_THREAD_REPLY = 6,
    FED_EDIT         = 7,
    FED_DELETE       = 8,
    FED_REACTION     = 9,
    FED_ATTACHMENT   = 10,
    FED_DOC_OP       = 11,
    FED_KEY_ROTATE   = 12,
    FED_CHANNEL_SYNC = 13,
} FedType;

typedef struct {
    FedType type;
    uint8_t from_hub[FED_HUB_KEY_BYTES];
    uint8_t to_hub[FED_HUB_KEY_BYTES];
    uint64_t seq;        // > every earlier seq on this link direction.
    int64_t sent_at_ms;  // Wall clock.
    // Slices point into the wire buffer (open) or the caller's data (seal).
    union {
        struct {
            StrSlice label;         // The sender's peer label ([a-z0-9-]).
            StrSlice channel_name;  // The primary channel it shares with the receiver.
        } hello;
        struct {
            uint64_t global_id;
            StrSlice name;          // Local part (a valid user name).
            bool has_e2ee_key;
            E2eePublicBundle e2ee_key;  // Signature checked by the receiver.
        } user;
        struct {
            uint64_t crypto_id;
            uint64_t global_id;
            bool is_member;
        } member;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t relay_id;      // The sending hub's message id (dedup, logs).
            ByteSlice ciphertext;   // 1..PROTO_MAX_E2EE_BYTES.
        } message;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t recipient_global_id;
            uint32_t epoch;
            ByteSlice ciphertext;   // 1..PROTO_MAX_SENDER_KEY_BYTES.
        } sender_key;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t relay_id;         // The reply's message id on the sending hub.
            uint64_t parent_relay_id;  // The thread root's relay/local id.
            ByteSlice ciphertext;      // 1..PROTO_MAX_E2EE_BYTES.
        } thread_reply;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t target_relay_id;  // Originating message id being edited.
            ByteSlice ciphertext;      // 1..PROTO_MAX_E2EE_BYTES.
        } edit;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t target_relay_id;  // Originating message id being deleted.
        } del;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t target_relay_id;
            bool is_add;
            StrSlice emoji;            // 1..FED_MAX_EMOJI_BYTES valid UTF-8.
        } reaction;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t relay_id;
            uint8_t sha256[32];        // Encrypted blob digest.
            uint64_t size_bytes;       // Ciphertext blob size in bytes.
            ByteSlice ciphertext;      // 1..PROTO_MAX_E2EE_BYTES.
        } attachment;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t doc_id;
            uint8_t doc_kind;          // ProtoDocKind.
            uint64_t seq;              // Document op sequence on sending hub.
            ByteSlice ciphertext;      // 1..PROTO_MAX_DOC_OP_BYTES.
        } doc_op;
        struct {
            uint64_t global_id;
            E2eePublicBundle e2ee_key;
            int64_t rotated_at_ms;
        } key_rotate;
        struct {
            uint64_t crypto_id;
            StrSlice channel_name;
            uint8_t history_scope;     // FedHistoryScope.
            int64_t history_since_ms;  // Meaningful when history_scope == FED_HISTORY_SINCE.
        } channel_sync;
    } body;
} FedEnvelope;

// Encodes and signs. ERR_INVALID_ARG for an envelope that would not open
// (bad ids, names, lengths); ERR_BUFFER_TOO_SMALL when out is too small.
ErrCode fed_envelope_seal(const FedEnvelope *env, const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], uint8_t *out,
                          size_t cap, size_t *out_len);

// Verifies and decodes, in this order: framing, the sender is expected_from
// (the pinned key), the signature, the receiver is self, seq > last_seq,
// the send time is within FED_MAX_SKEW_MS of now, and the body is
// well-formed. Any failure: ERR_CRYPTO (identity, signature, receiver),
// ERR_INTEGRITY (replay or clock) or ERR_MALFORMED_PACKET; *out untouched.
ErrCode fed_envelope_open(ByteSlice wire, const uint8_t expected_from[FED_HUB_KEY_BYTES],
                          const uint8_t self[FED_HUB_KEY_BYTES], uint64_t last_seq, int64_t now_wall_ms,
                          FedEnvelope *out);

#endif
