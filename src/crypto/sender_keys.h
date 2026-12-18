#ifndef CLACK_CRYPTO_SENDER_KEYS_H
#define CLACK_CRYPTO_SENDER_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/e2ee.h"

#define SK_CHAIN_KEY_BYTES        32u
#define SK_MAX_FORWARD_SKIP       2000u
#define SK_SKIPPED_WINDOW         64u
#define SK_SKIPPED_TTL_MS         (24ll * 60 * 60 * 1000)

#define SK_DIST_PLAIN_BYTES       (1u + 4u + 4u + SK_CHAIN_KEY_BYTES)
#define SK_DIST_SEALED_BYTES      (SK_DIST_PLAIN_BYTES + E2EE_ENVELOPE_OVERHEAD)

#define SK_AAD_BYTES                 52u
#define SK_AAD_V2_BYTES              61u
#define SK_ENVELOPE_HEADER_BYTES     (1u + 1u + 4u + 4u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)
#define SK_ENVELOPE_OVERHEAD         (SK_ENVELOPE_HEADER_BYTES + E2EE_TAG_BYTES)
#define SK_ENVELOPE_V2_HEADER_BYTES  (1u + 1u + 4u + 4u + 8u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)
#define SK_ENVELOPE_V2_OVERHEAD      (SK_ENVELOPE_V2_HEADER_BYTES + E2EE_TAG_BYTES)
#define SK_MAX_ENVELOPE_BYTES        (SK_ENVELOPE_V2_OVERHEAD + E2EE_MAX_INNER_PAYLOAD)

typedef struct {
    uint32_t epoch;
    uint32_t iteration;
    uint8_t chain_key[SK_CHAIN_KEY_BYTES];
} SkChain;

typedef struct {
    bool is_used;
    uint32_t iteration;
    int64_t expires_at_ms;
    uint8_t message_key[E2EE_KEY_BYTES];
} SkSkippedKey;

typedef struct {
    uint64_t channel_id;
    uint64_t sender_id;
    SkChain chain;
    SkSkippedKey skipped[SK_SKIPPED_WINDOW];
    uint32_t skipped_cursor;
} SkReceiver;

ErrCode sk_chain_generate(SkChain *out_chain);
void sk_chain_wipe(SkChain *chain);
ErrCode sk_chain_next_key(SkChain *chain, uint8_t out_message_key[E2EE_KEY_BYTES], uint32_t *out_iteration);

void sk_receiver_init(SkReceiver *rx, uint64_t channel_id, uint64_t sender_id, const SkChain *chain);
void sk_receiver_wipe(SkReceiver *rx);
void sk_receiver_expire(SkReceiver *rx, int64_t now_ms);
uint32_t sk_receiver_skipped_count(const SkReceiver *rx);
ErrCode sk_receiver_message_key(SkReceiver *rx, uint32_t iteration, int64_t now_ms,
                                uint8_t out_message_key[E2EE_KEY_BYTES]);

ErrCode sk_dist_seal(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle *recipient,
                     uint64_t recipient_user_id, uint64_t channel_id, const SkChain *chain,
                     uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode sk_dist_open(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle *sender,
                     uint64_t sender_user_id, uint64_t channel_id, uint32_t outer_epoch, ByteSlice sealed,
                     SkChain *out_chain);

ErrCode sk_group_seal(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,
                      uint64_t sender_id, uint64_t sender_msg_id, int64_t sender_ts_ms, ByteSlice plain,
                      uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode sk_group_seal_v2(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,
                         uint64_t author_id, uint64_t sender_msg_id, int64_t sender_ts_ms,
                         E2eeMsgKind kind, uint64_t target_message_id, ByteSlice plain,
                         uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode sk_group_peek(ByteSlice envelope, uint32_t *out_epoch, uint32_t *out_iteration);
ErrCode sk_group_open(const E2eePublicBundle *sender_bundle, SkReceiver *rx, uint64_t channel_id,
                      uint64_t sender_id, ByteSlice envelope, int64_t now_ms,
                      uint8_t *out_plain, size_t out_cap, size_t *out_len);
ErrCode sk_group_open_v2(const E2eePublicBundle *sender_bundle, SkReceiver *rx, uint64_t channel_id,
                         uint64_t author_id, E2eeMsgKind expected_kind, uint64_t expected_target_id,
                         ByteSlice envelope, int64_t now_ms,
                         uint8_t *out_plain, size_t out_cap, size_t *out_len);

#endif
