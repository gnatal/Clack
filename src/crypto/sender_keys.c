#include "crypto/sender_keys.h"

#include <sodium.h>
#include <stdlib.h>
#include <string.h>

#include "core/endian.h"

#define SK_DIST_VERSION        1u
#define SK_DIST_MAX_SEALED     512u  // PROTO_MAX_SENDER_KEY_BYTES
// Distinct from the DM envelope versions (1, 2) so the two can never be confused.
#define SK_ENVELOPE_VERSION    0x10u
#define SK_ENVELOPE_VERSION_V2 0x11u

static const uint8_t SK_MSG_DOMAIN[]    = "clack-sk-msg-v1";
static const uint8_t SK_CHAIN_DOMAIN[]  = "clack-sk-chain-v1";
static const uint8_t SK_DIST_DOMAIN[]   = "clack-skdm-key-v1";
static const uint8_t SK_AAD_DOMAIN[]    = "clack-grp-v1";
static const uint8_t SK_AAD_V2_DOMAIN[] = "clack-grp-v2";
static const uint8_t SK_SIG_DOMAIN[]    = "clack-grp-sig-v1";
static const uint8_t SK_SIG_V2_DOMAIN[] = "clack-grp-sig-v2";

_Static_assert(sizeof(SK_AAD_DOMAIN) - 1u + 40u == SK_AAD_BYTES, "group aad size");
_Static_assert(sizeof(SK_AAD_V2_DOMAIN) - 1u + 49u == SK_AAD_V2_BYTES, "group aad v2 size");
_Static_assert(SK_DIST_SEALED_BYTES <= 512u, "sealed sender key fits PROTO_MAX_SENDER_KEY_BYTES");

// Envelope field offsets (v1 & shared prefix).
#define SK_OFF_EPOCH        2u
#define SK_OFF_ITERATION    6u
#define SK_OFF_MSG_ID       10u
#define SK_OFF_TS           18u
#define SK_OFF_NONCE        26u
#define SK_OFF_SIG          (SK_OFF_NONCE + E2EE_NONCE_BYTES)
// Envelope v2 additional offsets.
#define SK_V2_OFF_TARGET    26u
#define SK_V2_OFF_NONCE     34u
#define SK_V2_OFF_SIG       (SK_V2_OFF_NONCE + E2EE_NONCE_BYTES)

// ===========================================================================
// Chains
// ===========================================================================

// BLAKE2b keyed with the chain key is a PRF: distinct constant inputs give
// independent outputs (the Signal "KDF_CK" construction, BLAKE2b for HMAC).
static void sk_kdf(const uint8_t chain_key[SK_CHAIN_KEY_BYTES], const uint8_t *domain, size_t domain_len,
                   uint8_t out[32]) {
    crypto_generichash(out, 32u, domain, domain_len, chain_key, SK_CHAIN_KEY_BYTES);
}

ErrCode sk_chain_generate(SkChain *out_chain) {
    if (out_chain == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out_chain, 0, sizeof(*out_chain));
    randombytes_buf(out_chain->chain_key, sizeof(out_chain->chain_key));
    while (out_chain->epoch == 0) {
        out_chain->epoch = randombytes_random();
    }
    return ERR_OK;
}

void sk_chain_wipe(SkChain *chain) {
    if (chain != NULL) {
        sodium_memzero(chain, sizeof(*chain));
    }
}

ErrCode sk_chain_next_key(SkChain *chain, uint8_t out_message_key[E2EE_KEY_BYTES], uint32_t *out_iteration) {
    if (chain == NULL || out_message_key == NULL) {
        return ERR_INVALID_ARG;
    }
    if (chain->iteration == UINT32_MAX) {
        return ERR_LIMIT_REACHED;
    }
    uint8_t next[SK_CHAIN_KEY_BYTES];
    sk_kdf(chain->chain_key, SK_MSG_DOMAIN, sizeof(SK_MSG_DOMAIN) - 1u, out_message_key);
    sk_kdf(chain->chain_key, SK_CHAIN_DOMAIN, sizeof(SK_CHAIN_DOMAIN) - 1u, next);
    memcpy(chain->chain_key, next, sizeof(next));
    sodium_memzero(next, sizeof(next));
    if (out_iteration != NULL) {
        *out_iteration = chain->iteration;
    }
    chain->iteration++;
    return ERR_OK;
}

void sk_receiver_init(SkReceiver *rx, uint64_t channel_id, uint64_t sender_id, const SkChain *chain) {
    if (rx == NULL || chain == NULL) {
        return;
    }
    memset(rx, 0, sizeof(*rx));
    rx->channel_id = channel_id;
    rx->sender_id = sender_id;
    rx->chain = *chain;
}

void sk_receiver_wipe(SkReceiver *rx) {
    if (rx != NULL) {
        sodium_memzero(rx, sizeof(*rx));
    }
}

static void sk_skipped_clear(SkSkippedKey *slot) {
    sodium_memzero(slot, sizeof(*slot));
}

void sk_receiver_expire(SkReceiver *rx, int64_t now_ms) {
    if (rx == NULL) {
        return;
    }
    for (uint32_t i = 0; i < SK_SKIPPED_WINDOW; i++) {
        if (rx->skipped[i].is_used && rx->skipped[i].expires_at_ms <= now_ms) {
            sk_skipped_clear(&rx->skipped[i]);
        }
    }
}

uint32_t sk_receiver_skipped_count(const SkReceiver *rx) {
    uint32_t count = 0;
    for (uint32_t i = 0; rx != NULL && i < SK_SKIPPED_WINDOW; i++) {
        count += rx->skipped[i].is_used ? 1u : 0u;
    }
    return count;
}

// Caches a skipped key, evicting (and wiping) the oldest when the window is full.
static void sk_skipped_store(SkReceiver *rx, uint32_t iteration, const uint8_t key[E2EE_KEY_BYTES],
                             int64_t now_ms) {
    SkSkippedKey *slot = &rx->skipped[rx->skipped_cursor];
    sk_skipped_clear(slot);
    slot->is_used = true;
    slot->iteration = iteration;
    slot->expires_at_ms = now_ms + SK_SKIPPED_TTL_MS;
    memcpy(slot->message_key, key, E2EE_KEY_BYTES);
    rx->skipped_cursor = (rx->skipped_cursor + 1u) % SK_SKIPPED_WINDOW;
}

static ErrCode sk_skipped_take(SkReceiver *rx, uint32_t iteration, int64_t now_ms,
                               uint8_t out_key[E2EE_KEY_BYTES]) {
    for (uint32_t i = 0; i < SK_SKIPPED_WINDOW; i++) {
        SkSkippedKey *slot = &rx->skipped[i];
        if (slot->is_used && slot->iteration == iteration && slot->expires_at_ms > now_ms) {
            memcpy(out_key, slot->message_key, E2EE_KEY_BYTES);
            sk_skipped_clear(slot);  // One use only: a replay finds nothing.
            return ERR_OK;
        }
    }
    return ERR_CRYPTO;  // Already used, evicted, expired, or never ours.
}

ErrCode sk_receiver_message_key(SkReceiver *rx, uint32_t iteration, int64_t now_ms,
                                uint8_t out_message_key[E2EE_KEY_BYTES]) {
    if (rx == NULL || out_message_key == NULL) {
        return ERR_INVALID_ARG;
    }
    sk_receiver_expire(rx, now_ms);
    if (iteration < rx->chain.iteration) {
        return sk_skipped_take(rx, iteration, now_ms, out_message_key);
    }
    if (iteration - rx->chain.iteration > SK_MAX_FORWARD_SKIP) {
        return ERR_CRYPTO;
    }
    uint8_t key[E2EE_KEY_BYTES];
    while (rx->chain.iteration < iteration) {
        uint32_t skipped_at = 0;
        ErrCode err = sk_chain_next_key(&rx->chain, key, &skipped_at);
        if (err != ERR_OK) {
            sodium_memzero(key, sizeof(key));
            return err;
        }
        sk_skipped_store(rx, skipped_at, key, now_ms);
    }
    sodium_memzero(key, sizeof(key));
    return sk_chain_next_key(&rx->chain, out_message_key, NULL);
}

// ===========================================================================
// Distribution (pairwise sealed Sender Keys)
// ===========================================================================

// The pairwise DM key for this channel (Part 9 derivation), then a
// domain-separated subkey so it can never decrypt (or be confused with) DMs.
static ErrCode sk_dist_key(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle *peer,
                           uint64_t peer_user_id, uint64_t channel_id, uint8_t out_key[E2EE_KEY_BYTES]) {
    uint8_t pair_key[E2EE_KEY_BYTES];
    ErrCode err = e2ee_derive_dm_key(self, self_user_id, peer, peer_user_id, channel_id, pair_key);
    if (err == ERR_OK) {
        crypto_generichash(out_key, E2EE_KEY_BYTES, SK_DIST_DOMAIN, sizeof(SK_DIST_DOMAIN) - 1u, pair_key,
                           sizeof(pair_key));
    }
    sodium_memzero(pair_key, sizeof(pair_key));
    return err;
}

static uint64_t sk_random_nonzero_u64(void) {
    uint64_t value = 0;
    while (value == 0) {
        randombytes_buf(&value, sizeof(value));
    }
    return value;
}

ErrCode sk_dist_seal(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle *recipient,
                     uint64_t recipient_user_id, uint64_t channel_id, const SkChain *chain,
                     uint8_t *out, size_t out_cap, size_t *out_len) {
    // recipient_user_id may be our own id (Part 15): the epoch is sealed to our
    // own identity so our other devices, which share it, can read our posts.
    if (self == NULL || recipient == NULL || chain == NULL || out == NULL || out_len == NULL ||
        chain->epoch == 0) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < SK_DIST_SEALED_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t key[E2EE_KEY_BYTES];
    ErrCode err = sk_dist_key(self, self_user_id, recipient, recipient_user_id, channel_id, key);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t plain[SK_DIST_PLAIN_BYTES];
    plain[0] = SK_DIST_VERSION;
    clack_write_u32_le(plain + 1u, chain->epoch);
    clack_write_u32_le(plain + 5u, chain->iteration);
    memcpy(plain + 9u, chain->chain_key, SK_CHAIN_KEY_BYTES);
    // The DM envelope binds channel_id and sender_id in AAD and signs with
    // our identity; the random message id only keeps envelopes distinct.
    err = e2ee_dm_seal(self, key, channel_id, self_user_id, sk_random_nonzero_u64(), 0,
                       bytes_make(plain, sizeof(plain)), out, out_cap, out_len);
    sodium_memzero(plain, sizeof(plain));
    sodium_memzero(key, sizeof(key));
    return err;
}

ErrCode sk_dist_open(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle *sender,
                     uint64_t sender_user_id, uint64_t channel_id, uint32_t outer_epoch, ByteSlice sealed,
                     SkChain *out_chain) {
    // sender_user_id may be our own id: a key from another of our devices.
    if (self == NULL || sender == NULL || out_chain == NULL || sealed.ptr == NULL || outer_epoch == 0) {
        return ERR_INVALID_ARG;
    }
    memset(out_chain, 0, sizeof(*out_chain));
    uint8_t key[E2EE_KEY_BYTES];
    ErrCode err = sk_dist_key(self, self_user_id, sender, sender_user_id, channel_id, key);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t plain[SK_DIST_MAX_SEALED];  // Larger than any valid plaintext.
    size_t plain_len = 0;
    err = e2ee_dm_open(sender, key, channel_id, sender_user_id, sealed, plain, sizeof(plain), &plain_len,
                       NULL, NULL);
    sodium_memzero(key, sizeof(key));
    if (err == ERR_OK && (plain_len != SK_DIST_PLAIN_BYTES || plain[0] != SK_DIST_VERSION ||
                          clack_read_u32_le(plain + 1u) != outer_epoch)) {
        err = ERR_CRYPTO;
    }
    if (err == ERR_OK) {
        out_chain->epoch = outer_epoch;
        out_chain->iteration = clack_read_u32_le(plain + 5u);
        memcpy(out_chain->chain_key, plain + 9u, SK_CHAIN_KEY_BYTES);
    }
    sodium_memzero(plain, sizeof(plain));
    return err;
}

// ===========================================================================
// Group messages
// ===========================================================================

static void sk_aad_build(uint64_t channel_id, uint64_t sender_id, uint32_t epoch, uint32_t iteration,
                         uint64_t msg_id, int64_t ts_ms, uint8_t out[SK_AAD_BYTES]) {
    size_t pos = sizeof(SK_AAD_DOMAIN) - 1u;
    memcpy(out, SK_AAD_DOMAIN, pos);
    clack_write_u64_le(out + pos, channel_id);
    clack_write_u64_le(out + pos + 8u, sender_id);
    clack_write_u32_le(out + pos + 16u, epoch);
    clack_write_u32_le(out + pos + 20u, iteration);
    clack_write_u64_le(out + pos + 24u, msg_id);
    clack_write_u64_le(out + pos + 32u, (uint64_t)ts_ms);
}

static void sk_sig_digest(const uint8_t aad[SK_AAD_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                          ByteSlice ciphertext, uint8_t out[64]) {
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, 64u);
    crypto_generichash_update(&st, SK_SIG_DOMAIN, sizeof(SK_SIG_DOMAIN) - 1u);
    crypto_generichash_update(&st, aad, SK_AAD_BYTES);
    crypto_generichash_update(&st, nonce, E2EE_NONCE_BYTES);
    crypto_generichash_update(&st, ciphertext.ptr, ciphertext.len);
    crypto_generichash_final(&st, out, 64u);
}

static void sk_write_header(uint8_t *out, uint32_t epoch, uint32_t iteration, uint64_t msg_id, int64_t ts_ms,
                            const uint8_t nonce[E2EE_NONCE_BYTES]) {
    out[0] = SK_ENVELOPE_VERSION;
    out[1] = 0u;
    clack_write_u32_le(out + SK_OFF_EPOCH, epoch);
    clack_write_u32_le(out + SK_OFF_ITERATION, iteration);
    clack_write_u64_le(out + SK_OFF_MSG_ID, msg_id);
    clack_write_u64_le(out + SK_OFF_TS, (uint64_t)ts_ms);
    memcpy(out + SK_OFF_NONCE, nonce, E2EE_NONCE_BYTES);
}

ErrCode sk_group_seal(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,
                      uint64_t sender_id, uint64_t sender_msg_id, int64_t sender_ts_ms, ByteSlice plain,
                      uint8_t *out, size_t out_cap, size_t *out_len) {
    if (sender_keys == NULL || chain == NULL || out == NULL || out_len == NULL || plain.ptr == NULL ||
        plain.len == 0 || plain.len > E2EE_MAX_INNER_PAYLOAD || channel_id == 0 || sender_id == 0 ||
        sender_msg_id == 0 || chain->epoch == 0) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < plain.len + SK_ENVELOPE_OVERHEAD) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t message_key[E2EE_KEY_BYTES];
    uint32_t iteration = 0;
    ErrCode err = sk_chain_next_key(chain, message_key, &iteration);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t aad[SK_AAD_BYTES];
    sk_aad_build(channel_id, sender_id, chain->epoch, iteration, sender_msg_id, sender_ts_ms, aad);
    // The message key is single-use, but a random 192-bit nonce costs nothing
    // and keeps the construction safe even if a key were ever reused.
    uint8_t nonce[E2EE_NONCE_BYTES];
    randombytes_buf(nonce, sizeof(nonce));
    uint8_t *ct = out + SK_ENVELOPE_HEADER_BYTES;
    size_t ct_len = 0;
    err = e2ee_aead_seal(message_key, nonce, bytes_make(aad, sizeof(aad)), plain, ct,
                         out_cap - SK_ENVELOPE_HEADER_BYTES, &ct_len);
    sodium_memzero(message_key, sizeof(message_key));
    if (err != ERR_OK) {
        return err;
    }
    sk_write_header(out, chain->epoch, iteration, sender_msg_id, sender_ts_ms, nonce);
    uint8_t digest[64];
    sk_sig_digest(aad, nonce, bytes_make(ct, ct_len), digest);
    crypto_sign_detached(out + SK_OFF_SIG, NULL, digest, sizeof(digest), sender_keys->ed25519_sk);
    *out_len = SK_ENVELOPE_HEADER_BYTES + ct_len;
    return ERR_OK;
}

ErrCode sk_group_peek(ByteSlice envelope, uint32_t *out_epoch, uint32_t *out_iteration) {
    if (envelope.ptr == NULL || out_epoch == NULL || out_iteration == NULL) {
        return ERR_INVALID_ARG;
    }
    if (envelope.len > SK_MAX_ENVELOPE_BYTES) {
        return ERR_CRYPTO;
    }
    if (envelope.len > SK_ENVELOPE_OVERHEAD && envelope.ptr[0] == SK_ENVELOPE_VERSION &&
        envelope.ptr[1] == 0u) {
        *out_epoch = clack_read_u32_le(envelope.ptr + SK_OFF_EPOCH);
        *out_iteration = clack_read_u32_le(envelope.ptr + SK_OFF_ITERATION);
        return (*out_epoch != 0) ? ERR_OK : ERR_CRYPTO;
    }
    if (envelope.len > SK_ENVELOPE_V2_OVERHEAD && envelope.ptr[0] == SK_ENVELOPE_VERSION_V2 &&
        envelope.ptr[1] <= (uint8_t)E2EE_MSG_DELETE) {
        *out_epoch = clack_read_u32_le(envelope.ptr + SK_OFF_EPOCH);
        *out_iteration = clack_read_u32_le(envelope.ptr + SK_OFF_ITERATION);
        return (*out_epoch != 0) ? ERR_OK : ERR_CRYPTO;
    }
    return ERR_CRYPTO;
}

// Ed25519 over the envelope's AAD, nonce and ciphertext; fills `aad`.
static ErrCode sk_verify_envelope(const E2eePublicBundle *sender_bundle, uint64_t channel_id, uint64_t sender_id,
                                  ByteSlice envelope, uint8_t aad[SK_AAD_BYTES]) {
    uint32_t epoch = clack_read_u32_le(envelope.ptr + SK_OFF_EPOCH);
    uint32_t iteration = clack_read_u32_le(envelope.ptr + SK_OFF_ITERATION);
    uint64_t msg_id = clack_read_u64_le(envelope.ptr + SK_OFF_MSG_ID);
    int64_t ts_ms = (int64_t)clack_read_u64_le(envelope.ptr + SK_OFF_TS);
    if (msg_id == 0) {
        return ERR_CRYPTO;
    }
    sk_aad_build(channel_id, sender_id, epoch, iteration, msg_id, ts_ms, aad);
    ByteSlice ct = bytes_make(envelope.ptr + SK_ENVELOPE_HEADER_BYTES, envelope.len - SK_ENVELOPE_HEADER_BYTES);
    uint8_t digest[64];
    sk_sig_digest(aad, envelope.ptr + SK_OFF_NONCE, ct, digest);
    if (crypto_sign_verify_detached(envelope.ptr + SK_OFF_SIG, digest, sizeof(digest),
                                    sender_bundle->ed25519_pk) != 0) {
        return ERR_CRYPTO;
    }
    return ERR_OK;
}

ErrCode sk_group_open(const E2eePublicBundle *sender_bundle, SkReceiver *rx, uint64_t channel_id,
                      uint64_t sender_id, ByteSlice envelope, int64_t now_ms,
                      uint8_t *out_plain, size_t out_cap, size_t *out_len) {
    if (sender_bundle == NULL || rx == NULL || out_plain == NULL || out_len == NULL || channel_id == 0 ||
        sender_id == 0 || rx->channel_id != channel_id || rx->sender_id != sender_id) {
        return ERR_INVALID_ARG;
    }
    if (envelope.ptr == NULL || envelope.len <= SK_ENVELOPE_OVERHEAD ||
        envelope.ptr[0] != SK_ENVELOPE_VERSION || envelope.ptr[1] != 0u) {
        return ERR_CRYPTO;
    }
    uint32_t epoch = 0;
    uint32_t iteration = 0;
    ErrCode err = sk_group_peek(envelope, &epoch, &iteration);
    if (err != ERR_OK || epoch != rx->chain.epoch) {
        return ERR_CRYPTO;
    }
    uint8_t aad[SK_AAD_BYTES];
    err = sk_verify_envelope(sender_bundle, channel_id, sender_id, envelope, aad);
    if (err != ERR_OK) {
        return err;
    }
    // Work on a copy: commit the ratchet only after the AEAD tag verifies.
    SkReceiver *work = malloc(sizeof(SkReceiver));
    if (work == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *work = *rx;
    uint8_t message_key[E2EE_KEY_BYTES];
    err = sk_receiver_message_key(work, iteration, now_ms, message_key);
    if (err == ERR_OK) {
        ByteSlice ct = bytes_make(envelope.ptr + SK_ENVELOPE_HEADER_BYTES,
                                  envelope.len - SK_ENVELOPE_HEADER_BYTES);
        err = e2ee_aead_open(message_key, envelope.ptr + SK_OFF_NONCE, bytes_make(aad, sizeof(aad)), ct,
                             out_plain, out_cap, out_len);
    }
    if (err == ERR_OK) {
        *rx = *work;
    }
    sodium_memzero(message_key, sizeof(message_key));
    sodium_memzero(work, sizeof(*work));
    free(work);
    work = NULL;
    return err;
}

static bool sk_kind_is_valid(uint8_t kind) {
    return kind == (uint8_t)E2EE_MSG_POST || kind == (uint8_t)E2EE_MSG_EDIT ||
           kind == (uint8_t)E2EE_MSG_DELETE;
}

static void sk_aad_v2_build(uint64_t channel_id, uint64_t author_id, uint32_t epoch, uint32_t iteration,
                            uint64_t msg_id, int64_t ts_ms, E2eeMsgKind kind, uint64_t target_id,
                            uint8_t out[SK_AAD_V2_BYTES]) {
    size_t pos = sizeof(SK_AAD_V2_DOMAIN) - 1u;
    memcpy(out, SK_AAD_V2_DOMAIN, pos);
    clack_write_u64_le(out + pos + 0u, channel_id);
    clack_write_u64_le(out + pos + 8u, author_id);
    clack_write_u32_le(out + pos + 16u, epoch);
    clack_write_u32_le(out + pos + 20u, iteration);
    clack_write_u64_le(out + pos + 24u, msg_id);
    clack_write_u64_le(out + pos + 32u, (uint64_t)ts_ms);
    out[pos + 40u] = (uint8_t)kind;
    clack_write_u64_le(out + pos + 41u, target_id);
}

static void sk_sig_digest_v2(const uint8_t aad[SK_AAD_V2_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                             ByteSlice ciphertext, uint8_t out[64]) {
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, 64u);
    crypto_generichash_update(&st, SK_SIG_V2_DOMAIN, sizeof(SK_SIG_V2_DOMAIN) - 1u);
    crypto_generichash_update(&st, aad, SK_AAD_V2_BYTES);
    crypto_generichash_update(&st, nonce, E2EE_NONCE_BYTES);
    crypto_generichash_update(&st, ciphertext.ptr, ciphertext.len);
    crypto_generichash_final(&st, out, 64u);
}

ErrCode sk_group_seal_v2(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,
                         uint64_t author_id, uint64_t sender_msg_id, int64_t sender_ts_ms,
                         E2eeMsgKind kind, uint64_t target_message_id, ByteSlice plain,
                         uint8_t *out, size_t out_cap, size_t *out_len) {
    if (sender_keys == NULL || chain == NULL || out == NULL || out_len == NULL || plain.ptr == NULL ||
        plain.len == 0 || plain.len > E2EE_MAX_INNER_PAYLOAD || channel_id == 0 || author_id == 0 ||
        sender_msg_id == 0 || chain->epoch == 0 || !sk_kind_is_valid((uint8_t)kind)) {
        return ERR_INVALID_ARG;
    }
    if ((kind == E2EE_MSG_POST && target_message_id != 0) ||
        (kind != E2EE_MSG_POST && target_message_id == 0)) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < plain.len + SK_ENVELOPE_V2_OVERHEAD) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t message_key[E2EE_KEY_BYTES];
    uint32_t iteration = 0;
    ErrCode err = sk_chain_next_key(chain, message_key, &iteration);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t aad[SK_AAD_V2_BYTES];
    sk_aad_v2_build(channel_id, author_id, chain->epoch, iteration, sender_msg_id, sender_ts_ms,
                    kind, target_message_id, aad);
    uint8_t nonce[E2EE_NONCE_BYTES];
    randombytes_buf(nonce, sizeof(nonce));
    uint8_t *ct = out + SK_ENVELOPE_V2_HEADER_BYTES;
    size_t ct_len = 0;
    err = e2ee_aead_seal(message_key, nonce, bytes_make(aad, sizeof(aad)), plain, ct,
                         out_cap - SK_ENVELOPE_V2_HEADER_BYTES, &ct_len);
    sodium_memzero(message_key, sizeof(message_key));
    if (err != ERR_OK) {
        return err;
    }
    out[0] = SK_ENVELOPE_VERSION_V2;
    out[1] = (uint8_t)kind;
    clack_write_u32_le(out + SK_OFF_EPOCH, chain->epoch);
    clack_write_u32_le(out + SK_OFF_ITERATION, iteration);
    clack_write_u64_le(out + SK_OFF_MSG_ID, sender_msg_id);
    clack_write_u64_le(out + SK_OFF_TS, (uint64_t)sender_ts_ms);
    clack_write_u64_le(out + SK_V2_OFF_TARGET, target_message_id);
    memcpy(out + SK_V2_OFF_NONCE, nonce, E2EE_NONCE_BYTES);
    uint8_t digest[64];
    sk_sig_digest_v2(aad, nonce, bytes_make(ct, ct_len), digest);
    crypto_sign_detached(out + SK_V2_OFF_SIG, NULL, digest, sizeof(digest), sender_keys->ed25519_sk);
    *out_len = SK_ENVELOPE_V2_HEADER_BYTES + ct_len;
    return ERR_OK;
}

ErrCode sk_group_open_v2(const E2eePublicBundle *sender_bundle, SkReceiver *rx, uint64_t channel_id,
                         uint64_t author_id, E2eeMsgKind expected_kind, uint64_t expected_target_id,
                         ByteSlice envelope, int64_t now_ms,
                         uint8_t *out_plain, size_t out_cap, size_t *out_len) {
    if (sender_bundle == NULL || rx == NULL || out_plain == NULL || out_len == NULL || channel_id == 0 ||
        author_id == 0 || rx->channel_id != channel_id || rx->sender_id != author_id ||
        envelope.ptr == NULL || !sk_kind_is_valid((uint8_t)expected_kind)) {
        return ERR_INVALID_ARG;
    }
    if (envelope.len > 0 && envelope.ptr[0] == SK_ENVELOPE_VERSION) {
        if (expected_kind != E2EE_MSG_POST || expected_target_id != 0) {
            return ERR_CRYPTO;
        }
        return sk_group_open(sender_bundle, rx, channel_id, author_id, envelope, now_ms,
                             out_plain, out_cap, out_len);
    }
    if (envelope.len <= SK_ENVELOPE_V2_OVERHEAD || envelope.len > SK_MAX_ENVELOPE_BYTES ||
        envelope.ptr[0] != SK_ENVELOPE_VERSION_V2 || envelope.ptr[1] != (uint8_t)expected_kind) {
        return ERR_CRYPTO;
    }
    uint32_t epoch = clack_read_u32_le(envelope.ptr + SK_OFF_EPOCH);
    uint32_t iteration = clack_read_u32_le(envelope.ptr + SK_OFF_ITERATION);
    uint64_t msg_id = clack_read_u64_le(envelope.ptr + SK_OFF_MSG_ID);
    int64_t ts_ms = (int64_t)clack_read_u64_le(envelope.ptr + SK_OFF_TS);
    uint64_t target_id = clack_read_u64_le(envelope.ptr + SK_V2_OFF_TARGET);
    if (epoch == 0 || epoch != rx->chain.epoch || msg_id == 0 || target_id != expected_target_id) {
        return ERR_CRYPTO;
    }
    uint8_t aad[SK_AAD_V2_BYTES];
    sk_aad_v2_build(channel_id, author_id, epoch, iteration, msg_id, ts_ms, expected_kind,
                    expected_target_id, aad);
    ByteSlice ct = bytes_make(envelope.ptr + SK_ENVELOPE_V2_HEADER_BYTES,
                              envelope.len - SK_ENVELOPE_V2_HEADER_BYTES);
    uint8_t digest[64];
    sk_sig_digest_v2(aad, envelope.ptr + SK_V2_OFF_NONCE, ct, digest);
    if (crypto_sign_verify_detached(envelope.ptr + SK_V2_OFF_SIG, digest, sizeof(digest),
                                    sender_bundle->ed25519_pk) != 0) {
        return ERR_CRYPTO;
    }
    SkReceiver *work = malloc(sizeof(SkReceiver));
    if (work == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    *work = *rx;
    uint8_t message_key[E2EE_KEY_BYTES];
    ErrCode err = sk_receiver_message_key(work, iteration, now_ms, message_key);
    if (err == ERR_OK) {
        err = e2ee_aead_open(message_key, envelope.ptr + SK_V2_OFF_NONCE, bytes_make(aad, sizeof(aad)), ct,
                             out_plain, out_cap, out_len);
    }
    if (err == ERR_OK) {
        *rx = *work;
    }
    sodium_memzero(message_key, sizeof(message_key));
    sodium_memzero(work, sizeof(*work));
    free(work);
    work = NULL;
    return err;
}
