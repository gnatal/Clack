#ifndef CLACK_NET_FED_H
#define CLACK_NET_FED_H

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

typedef enum {
    FED_HISTORY_NEW_ONLY = 0,
    FED_HISTORY_SINCE    = 1,
} FedHistoryScope;

typedef enum {
    FED_HELLO        = 1,
    FED_USER         = 2,
    FED_MEMBER       = 3,
    FED_MESSAGE      = 4,
    FED_SENDER_KEY   = 5,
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
    uint64_t seq;
    int64_t sent_at_ms;
    union {
        struct {
            StrSlice label;
            StrSlice channel_name;
        } hello;
        struct {
            uint64_t global_id;
            StrSlice name;
            bool has_e2ee_key;
            E2eePublicBundle e2ee_key;
        } user;
        struct {
            uint64_t crypto_id;
            uint64_t global_id;
            bool is_member;
        } member;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t relay_id;
            ByteSlice ciphertext;
        } message;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t recipient_global_id;
            uint32_t epoch;
            ByteSlice ciphertext;
        } sender_key;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t relay_id;
            uint64_t parent_relay_id;
            ByteSlice ciphertext;
        } thread_reply;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t target_relay_id;
            ByteSlice ciphertext;
        } edit;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t target_relay_id;
        } del;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t target_relay_id;
            bool is_add;
            StrSlice emoji;
        } reaction;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t relay_id;
            uint8_t sha256[32];
            uint64_t size_bytes;
            ByteSlice ciphertext;
        } attachment;
        struct {
            uint64_t crypto_id;
            uint64_t sender_global_id;
            uint64_t doc_id;
            uint8_t doc_kind;
            uint64_t seq;
            ByteSlice ciphertext;
        } doc_op;
        struct {
            uint64_t global_id;
            E2eePublicBundle e2ee_key;
            int64_t rotated_at_ms;
        } key_rotate;
        struct {
            uint64_t crypto_id;
            StrSlice channel_name;
            uint8_t history_scope;
            int64_t history_since_ms;
        } channel_sync;
    } body;
} FedEnvelope;

ErrCode fed_envelope_seal(const FedEnvelope *env, const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], uint8_t *out,
                          size_t cap, size_t *out_len);

ErrCode fed_envelope_open(ByteSlice wire, const uint8_t expected_from[FED_HUB_KEY_BYTES],
                          const uint8_t self[FED_HUB_KEY_BYTES], uint64_t last_seq, int64_t now_wall_ms,
                          FedEnvelope *out);

#endif
