#ifndef CLACK_CRYPTO_SENDER_KEYS_H
#define CLACK_CRYPTO_SENDER_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/e2ee.h"

// Group channel E2EE with Sender Keys (Part 10). See documentation/sender_keys.md.
//
// Each member owns one outgoing chain per channel ("Sender Key"): a random
// 32-byte chain_key tagged with a random 32-bit epoch id. It is handed to every
// other member once, sealed pairwise (X25519 + BLAKE2b + XChaCha20-Poly1305 +
// Ed25519, reusing the Part 9 DM primitives). Each message then costs ONE
// encryption regardless of member count:
//
//   message_key = BLAKE2b-256(key = chain_key, "clack-sk-msg-v1")
//   chain_key'  = BLAKE2b-256(key = chain_key, "clack-sk-chain-v1")
//
// Used chain and message keys are wiped immediately (forward secrecy within
// an epoch). Every envelope is signed with the sender's Ed25519 identity key,
// because a symmetric chain alone would let any member forge any other
// member's messages. A member leaving makes everyone else generate a new
// epoch, so the old chain keys the leaver holds decrypt nothing new.
//
// Built only on libsodium (no custom primitives).

#define SK_CHAIN_KEY_BYTES        32u
// Furthest a single message may ratchet a receiver forward. Bounds the work
// (and the skipped keys) one hostile envelope can cause.
#define SK_MAX_FORWARD_SKIP       2000u
// Skipped message keys kept for out-of-order delivery, per receiver chain.
#define SK_SKIPPED_WINDOW         64u
#define SK_SKIPPED_TTL_MS         (24ll * 60 * 60 * 1000)

// Distribution plaintext: version(1) + epoch(4) + iteration(4) + chain_key(32).
#define SK_DIST_PLAIN_BYTES       (1u + 4u + 4u + SK_CHAIN_KEY_BYTES)
#define SK_DIST_SEALED_BYTES      (SK_DIST_PLAIN_BYTES + E2EE_ENVELOPE_OVERHEAD)

// AAD v1: "clack-grp-v1"(12) + channel_id(8) + sender_id(8) + epoch(4) +
// iteration(4) + sender_msg_id(8) + sender_ts_ms(8) = 52 bytes.
#define SK_AAD_BYTES                 52u
// AAD v2 (Part 12 / protocol_v11): binds msg_kind(1) + target_message_id(8) alongside author_id.
#define SK_AAD_V2_BYTES              61u
// Envelope header v1: version(1) + flags(1) + epoch(4) + iteration(4) +
// sender_msg_id(8) + sender_ts_ms(8) + nonce(24) + ed25519_sig(64) = 114 bytes.
#define SK_ENVELOPE_HEADER_BYTES     (1u + 1u + 4u + 4u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)
#define SK_ENVELOPE_OVERHEAD         (SK_ENVELOPE_HEADER_BYTES + E2EE_TAG_BYTES)
// Envelope header v2: + target_message_id(8) = 122 bytes; + tag(16) = 138 bytes.
#define SK_ENVELOPE_V2_HEADER_BYTES  (1u + 1u + 4u + 4u + 8u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)
#define SK_ENVELOPE_V2_OVERHEAD      (SK_ENVELOPE_V2_HEADER_BYTES + E2EE_TAG_BYTES)
#define SK_MAX_ENVELOPE_BYTES        (SK_ENVELOPE_V2_OVERHEAD + E2EE_MAX_INNER_PAYLOAD)

// One Sender Key chain (ours to send with, or a copy of a peer's).
typedef struct {
    uint32_t epoch;       // Random non-zero id, logged in every envelope header.
    uint32_t iteration;   // Index of the next message key.
    uint8_t chain_key[SK_CHAIN_KEY_BYTES];  // SECRET.
} SkChain;

typedef struct {
    bool is_used;
    uint32_t iteration;
    int64_t expires_at_ms;
    uint8_t message_key[E2EE_KEY_BYTES];  // SECRET.
} SkSkippedKey;

// A peer's chain as we receive it, with the out-of-order window.
typedef struct {
    uint64_t channel_id;
    uint64_t sender_id;
    SkChain chain;
    SkSkippedKey skipped[SK_SKIPPED_WINDOW];
    uint32_t skipped_cursor;  // Next slot to (re)use: the oldest one.
} SkReceiver;

// --- Chains ---------------------------------------------------------------

// A fresh chain: random chain_key, random non-zero epoch, iteration 0.
ErrCode sk_chain_generate(SkChain *out_chain);
void sk_chain_wipe(SkChain *chain);
// The message key for chain->iteration, then ratchets the chain forward and
// wipes the old chain key. ERR_LIMIT_REACHED when the chain is exhausted
// (the caller rotates to a new epoch).
ErrCode sk_chain_next_key(SkChain *chain, uint8_t out_message_key[E2EE_KEY_BYTES], uint32_t *out_iteration);

void sk_receiver_init(SkReceiver *rx, uint64_t channel_id, uint64_t sender_id, const SkChain *chain);
void sk_receiver_wipe(SkReceiver *rx);
// Wipes skipped keys whose timer ran out.
void sk_receiver_expire(SkReceiver *rx, int64_t now_ms);
// Number of skipped keys currently held (tests and diagnostics).
uint32_t sk_receiver_skipped_count(const SkReceiver *rx);
// The message key for `iteration`, ratcheting forward (and caching skipped
// keys) or consuming a cached skipped key. Each key is handed out at most
// once: a second request for the same iteration fails with ERR_CRYPTO.
// Mutates rx; sk_group_open only commits the result after authentication.
ErrCode sk_receiver_message_key(SkReceiver *rx, uint32_t iteration, int64_t now_ms,
                                uint8_t out_message_key[E2EE_KEY_BYTES]);

// --- Distribution (pairwise sealed) ----------------------------------------

// Seals `chain` (its CURRENT iteration: a late joiner cannot read anything
// sent before) for one recipient. Writes SK_DIST_SEALED_BYTES.
ErrCode sk_dist_seal(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle *recipient,
                     uint64_t recipient_user_id, uint64_t channel_id, const SkChain *chain,
                     uint8_t *out, size_t out_cap, size_t *out_len);
// Verifies the sender's signature, decrypts, and checks the sealed epoch
// equals `outer_epoch` (the routing copy the hub saw).
ErrCode sk_dist_open(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle *sender,
                     uint64_t sender_user_id, uint64_t channel_id, uint32_t outer_epoch, ByteSlice sealed,
                     SkChain *out_chain);

// --- Group messages --------------------------------------------------------

// Seals `plain` with the chain's next message key (ratcheting it) under a
// fresh 192-bit nonce, binds the routing context in AAD and signs with the
// sender's Ed25519 identity.
ErrCode sk_group_seal(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,
                      uint64_t sender_id, uint64_t sender_msg_id, int64_t sender_ts_ms, ByteSlice plain,
                      uint8_t *out, size_t out_cap, size_t *out_len);
// Part 12 (v2): binds msg_kind and target_message_id with author_id (sender_id) into AAD & signature.
ErrCode sk_group_seal_v2(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,
                         uint64_t author_id, uint64_t sender_msg_id, int64_t sender_ts_ms,
                         E2eeMsgKind kind, uint64_t target_message_id, ByteSlice plain,
                         uint8_t *out, size_t out_cap, size_t *out_len);
// Reads the cleartext epoch/iteration so the caller can pick the receiver
// chain (works for both v1 and v2 group envelopes). Nothing here is trusted
// until sk_group_open / sk_group_open_v2 succeeds.
ErrCode sk_group_peek(ByteSlice envelope, uint32_t *out_epoch, uint32_t *out_iteration);
// Verifies the Ed25519 signature first, then derives the message key on a
// copy of rx and decrypts; rx is only updated when everything checks out, so
// a forged or corrupted envelope can never advance (or wipe) a chain.
ErrCode sk_group_open(const E2eePublicBundle *sender_bundle, SkReceiver *rx, uint64_t channel_id,
                      uint64_t sender_id, ByteSlice envelope, int64_t now_ms,
                      uint8_t *out_plain, size_t out_cap, size_t *out_len);
// Part 12 (v2): verifies expected (kind, target_message_id, author_id) in AAD and signature.
// Also accepts v1 envelopes when expected_kind == E2EE_MSG_POST && expected_target_id == 0.
ErrCode sk_group_open_v2(const E2eePublicBundle *sender_bundle, SkReceiver *rx, uint64_t channel_id,
                         uint64_t author_id, E2eeMsgKind expected_kind, uint64_t expected_target_id,
                         ByteSlice envelope, int64_t now_ms,
                         uint8_t *out_plain, size_t out_cap, size_t *out_len);

#endif
