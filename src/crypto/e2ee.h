#ifndef CLACK_CRYPTO_E2EE_H
#define CLACK_CRYPTO_E2EE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

// End-to-End Encryption primitives for Part 9 (Cryptographic Identity & 1:1 DM E2EE).
// Built exclusively on libsodium (zero custom crypto):
//   * Long-term Ed25519 signing identity + X25519 key-exchange keypair
//   * Signed public key bundles verified by peers and pinned via TOFU
//   * Argon2id (v1.3) + XChaCha20-Poly1305 encryption of private keys at rest
//   * Pairwise 1:1 DM session keys via X25519 + domain-separated BLAKE2b-256
//   * XChaCha20-Poly1305 AEAD (192-bit CSPRNG nonces) with AAD binding
//     (channel_id || sender_id || message_id || timestamp_ms) + Ed25519 signature
//   * 60-digit comparable Safety Numbers
//   * Streaming client-side file attachment encryption (random 256-bit key)

#define E2EE_ED25519_PK_BYTES       32u
#define E2EE_ED25519_SK_BYTES       64u
#define E2EE_X25519_PK_BYTES        32u
#define E2EE_X25519_SK_BYTES        32u
#define E2EE_SIG_BYTES              64u
#define E2EE_KEY_BYTES              32u
#define E2EE_NONCE_BYTES            24u
#define E2EE_TAG_BYTES              16u
#define E2EE_SALT_BYTES             16u
#define E2EE_FILE_HEADER_BYTES      ATTACH_FILE_HEADER_BYTES
#define E2EE_FILE_CHUNK_BYTES       65536u
#define E2EE_FILE_CHUNK_ABYTES      17u

// Sealed identity at rest: version(1) + cost(1) + salt(16) + nonce(24) +
// ciphertext(64 + 32) + tag(16) = 154 bytes.
#define E2EE_SEALED_IDENTITY_BYTES  (1u + 1u + E2EE_SALT_BYTES + E2EE_NONCE_BYTES + \
                                     E2EE_ED25519_SK_BYTES + E2EE_X25519_SK_BYTES + E2EE_TAG_BYTES)

// AAD v1: "clack-dm-v1"(11) + channel_id(8) + sender_id(8) + msg_id(8) + ts_ms(8) = 43 bytes.
#define E2EE_AAD_BYTES              43u
// AAD v2 (Part 12 / protocol_v11): binds msg_kind(1) and target_message_id(8) alongside
// channel_id and author_user_id (sender_id) so edits/deletes cannot be retargeted or forged.
#define E2EE_AAD_V2_BYTES           52u

// DM envelope header v1: version(1) + flags(1) + sender_msg_id(8) + sender_ts_ms(8) +
// nonce(24) + ed25519_sig(64) = 106 bytes; plus AEAD tag (16) = 122 bytes overhead.
#define E2EE_ENVELOPE_HEADER_BYTES  (1u + 1u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)
#define E2EE_ENVELOPE_OVERHEAD      (E2EE_ENVELOPE_HEADER_BYTES + E2EE_TAG_BYTES)

// DM envelope header v2: version(1) + msg_kind(1) + sender_msg_id(8) + sender_ts_ms(8) +
// target_message_id(8) + nonce(24) + ed25519_sig(64) = 114 bytes; + tag(16) = 130 bytes.
#define E2EE_ENVELOPE_V2_HEADER_BYTES (1u + 1u + 8u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)
#define E2EE_ENVELOPE_V2_OVERHEAD     (E2EE_ENVELOPE_V2_HEADER_BYTES + E2EE_TAG_BYTES)

// Inner plaintext payload maximum size (v3, Part 18):
// version(1) + msg_kind(1) + flags(1) + parent_id(8) + target_message_id(8) +
// text_len(2) + text(8192) + att_count(1) + 10 * attachment(274) = 10954 bytes.
#define E2EE_MAX_TEXT_BYTES         8192u
#define E2EE_ATTACHMENT_INNER_MAX   (32u + 24u + 32u + 32u + 8u + 8u + 1u + 2u + 2u + 4u + 1u + \
                                     ATTACH_MAX_NAME_BYTES)
#define E2EE_MAX_INNER_PAYLOAD      (22u + E2EE_MAX_TEXT_BYTES + \
                                     ATTACH_MAX_PER_MESSAGE * E2EE_ATTACHMENT_INNER_MAX)
#define E2EE_MAX_ENVELOPE_BYTES     (E2EE_ENVELOPE_V2_OVERHEAD + E2EE_MAX_INNER_PAYLOAD)

// 12 groups of 5 decimal digits separated by 11 spaces + NUL = 72 bytes.
#define E2EE_SAFETY_NUMBER_CHARS    72u
// Compact Ed25519 fingerprint: 8 groups of 4 hex digits + 7 spaces + NUL = 40 bytes.
#define E2EE_FINGERPRINT_CHARS      40u

typedef enum {
    E2EE_KDF_INTERACTIVE = 0,  // Production Argon2id interactive parameters.
    E2EE_KDF_MIN         = 1,  // Fast minimum cost for unit/integration tests.
} E2eeKdfCost;

// Public key bundle published to the hub key directory and verified by peers.
typedef struct {
    uint8_t ed25519_pk[E2EE_ED25519_PK_BYTES];
    uint8_t x25519_pk[E2EE_X25519_PK_BYTES];
    // Detached Ed25519 signature over ("clack-e2ee-id-v1" || ed25519_pk || x25519_pk).
    uint8_t signature[E2EE_SIG_BYTES];
} E2eePublicBundle;

// Full device identity held in memory only while the account is unlocked.
typedef struct {
    E2eePublicBundle pub;
    uint8_t ed25519_sk[E2EE_ED25519_SK_BYTES];  // SECRET.
    uint8_t x25519_sk[E2EE_X25519_SK_BYTES];    // SECRET.
} E2eeIdentity;

// Inner encrypted message operation tag (Part 12 / protocol_v11).
typedef enum {
    E2EE_MSG_POST   = 0,  // MSG_POST: new message or thread reply.
    E2EE_MSG_EDIT   = 1,  // MSG_EDIT: author edit of target_message_id.
    E2EE_MSG_DELETE = 2,  // MSG_DELETE: author tombstone deleting target_message_id.
} E2eeMsgKind;

// Input descriptor for encoding a v2/v3 inner plaintext payload.
typedef struct {
    E2eeMsgKind kind;
    uint64_t parent_id;             // MSG_POST only: 0 for top-level, non-zero for thread reply.
    bool broadcast_to_channel;      // MSG_POST thread reply only: "Also send to #channel".
    uint64_t target_message_id;     // MSG_EDIT / MSG_DELETE only: non-zero target message id.
    StrSlice text;                  // Required for EDIT; empty for DELETE; optional for POST w/ attachment.
    const Attachment *attachment;   // MSG_POST only; primary attachment, may be NULL.
    // Part 18 (v16): optional additional attachments [1..extra_attachment_count] (requires attachment != NULL).
    const Attachment *extra_attachments;
    uint8_t extra_attachment_count; // 0..(ATTACH_MAX_PER_MESSAGE - 1).
} E2eePayloadInput;

// Decoded inner plaintext payload of a 1:1 DM or group E2EE message (v1, v2, or v3).
typedef struct {
    E2eeMsgKind kind;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint64_t target_message_id;
    StrSlice text;  // Slice into caller's decode buffer (may be empty if has_attachment or DELETE).
    bool has_attachment;
    Attachment attachment;  // Validated, with e2ee.is_encrypted == true (attachment 0).
    // Part 18 (v16): total attachments (0..ATTACH_MAX_PER_MESSAGE) and extra attachments [1..N-1].
    uint8_t attachment_count;
    Attachment extra_attachments[ATTACH_MAX_PER_MESSAGE - 1u];
} E2eeDmPayload;

// Returns attachment at `index` (0..p->attachment_count-1), or NULL if out of range.
const Attachment *e2ee_payload_attachment(const E2eeDmPayload *p, uint8_t index);

// Sliding replay-rejection window for sender_msg_id values per (channel, sender).
#define E2EE_REPLAY_WINDOW_SIZE 64u
typedef struct {
    uint64_t seen[E2EE_REPLAY_WINDOW_SIZE];
    uint32_t count;
    uint32_t cursor;
} E2eeReplayWindow;

// --- Device Identity & Argon2id At-Rest Sealing ----------------------------

ErrCode e2ee_identity_generate(E2eeIdentity *out_id);
bool    e2ee_bundle_verify(const E2eePublicBundle *bundle);
void    e2ee_identity_wipe(E2eeIdentity *id);

// Direct Argon2id v1.3 key derivation (crypto_pwhash_ALG_ARGON2ID13).
ErrCode e2ee_argon2id_derive(ByteSlice passphrase, const uint8_t salt[E2EE_SALT_BYTES],
                             uint64_t opslimit, size_t memlimit,
                             uint8_t out_key[E2EE_KEY_BYTES]);

// Encrypts/decrypts the identity's private keys using Argon2id + XChaCha20-Poly1305.
ErrCode e2ee_identity_seal(const E2eeIdentity *id, ByteSlice passphrase, E2eeKdfCost cost,
                           uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode e2ee_identity_open(ByteSlice sealed, ByteSlice passphrase, E2eeIdentity *out_id);
// Rebuilds a full identity (public bundle re-derived and re-signed) from its
// secret halves: ed25519_sk(64) || x25519_sk(32). Part 15 device linking.
#define E2EE_IDENTITY_SECRETS_BYTES (E2EE_ED25519_SK_BYTES + E2EE_X25519_SK_BYTES)
ErrCode e2ee_identity_from_secrets(const uint8_t secrets[E2EE_IDENTITY_SECRETS_BYTES], E2eeIdentity *out_id);

// --- Key Exchange & Safety Numbers -----------------------------------------

// Raw X25519 scalar multiplication; returns ERR_CRYPTO on low-order/all-zero output.
ErrCode e2ee_x25519_shared_secret(const uint8_t my_sk[E2EE_X25519_SK_BYTES],
                                  const uint8_t peer_pk[E2EE_X25519_PK_BYTES],
                                  uint8_t out_shared[E2EE_KEY_BYTES]);

// Derives the symmetric 256-bit 1:1 DM key via X25519 + domain-separated BLAKE2b.
// Verifies peer_bundle first. Canonical ordering ensures both peers (and
// notes-to-self) derive the exact same key for channel_id.
ErrCode e2ee_derive_dm_key(const E2eeIdentity *self_id, uint64_t self_user_id,
                           const E2eePublicBundle *peer_bundle, uint64_t peer_user_id,
                           uint64_t channel_id, uint8_t out_key[E2EE_KEY_BYTES]);

// Comparable 60-digit Safety Number (12 groups of 5 digits). Symmetric: both
// peers always produce the identical string regardless of argument order.
void e2ee_safety_number(uint64_t user_a, const uint8_t ed25519_a[E2EE_ED25519_PK_BYTES],
                        uint64_t user_b, const uint8_t ed25519_b[E2EE_ED25519_PK_BYTES],
                        char out[E2EE_SAFETY_NUMBER_CHARS]);

void e2ee_key_fingerprint(const uint8_t ed25519_pk[E2EE_ED25519_PK_BYTES],
                          char out[E2EE_FINGERPRINT_CHARS]);

// --- Raw XChaCha20-Poly1305 AEAD & AAD Binding -----------------------------

void e2ee_aad_build(uint64_t channel_id, uint64_t sender_id, uint64_t message_id,
                    int64_t timestamp_ms, uint8_t out_aad[E2EE_AAD_BYTES]);

ErrCode e2ee_aead_seal(const uint8_t key[E2EE_KEY_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                       ByteSlice aad, ByteSlice plain,
                       uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode e2ee_aead_open(const uint8_t key[E2EE_KEY_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                       ByteSlice aad, ByteSlice cipher,
                       uint8_t *out, size_t out_cap, size_t *out_len);

// --- 1:1 DM Envelope (XChaCha20-Poly1305 + Ed25519 Authenticity) -----------

ErrCode e2ee_dm_payload_encode(StrSlice text, const Attachment *encrypted_att_or_null,
                               uint8_t *out, size_t out_cap, size_t *out_len);
// Part 12 (v2): encodes MSG_POST (with optional parent_id + broadcast_to_channel),
// MSG_EDIT (target_message_id + new text), or MSG_DELETE (target_message_id tombstone).
ErrCode e2ee_payload_encode_v2(const E2eePayloadInput *input,
                               uint8_t *out, size_t out_cap, size_t *out_len);
// Decodes both v1 and v2 inner payloads.
ErrCode e2ee_dm_payload_decode(ByteSlice data, E2eeDmPayload *out_payload);

void e2ee_aad_v2_build(uint64_t channel_id, uint64_t author_id, uint64_t message_id,
                       int64_t timestamp_ms, E2eeMsgKind kind, uint64_t target_message_id,
                       uint8_t out_aad[E2EE_AAD_V2_BYTES]);

// Seals `plain_payload` under `dm_key` with a fresh 192-bit CSPRNG nonce,
// binds (channel_id, sender_id, sender_msg_id, sender_ts_ms) in AAD, and signs
// (AAD || nonce || ciphertext) with `sender_id_keys->ed25519_sk`.
ErrCode e2ee_dm_seal(const E2eeIdentity *sender_keys, const uint8_t dm_key[E2EE_KEY_BYTES],
                     uint64_t channel_id, uint64_t sender_id, uint64_t sender_msg_id,
                     int64_t sender_ts_ms, ByteSlice plain_payload,
                     uint8_t *out, size_t out_cap, size_t *out_len);

// Part 12 (v2): binds msg_kind and target_message_id together with author_id (sender_id)
// into the AEAD AAD and Ed25519 signature so edits/deletes are cryptographically bound.
ErrCode e2ee_dm_seal_v2(const E2eeIdentity *sender_keys, const uint8_t dm_key[E2EE_KEY_BYTES],
                        uint64_t channel_id, uint64_t author_id, uint64_t sender_msg_id,
                        int64_t sender_ts_ms, E2eeMsgKind kind, uint64_t target_message_id,
                        ByteSlice plain_payload, uint8_t *out, size_t out_cap, size_t *out_len);

// Verifies the Ed25519 signature against `sender_bundle->ed25519_pk`, reconstructs
// the AAD using the authenticated routing fields (channel_id, sender_id) plus
// envelope (sender_msg_id, sender_ts_ms), and unlocks XChaCha20-Poly1305.
// Optionally returns sender_msg_id and sender_ts_ms for replay tracking.
ErrCode e2ee_dm_open(const E2eePublicBundle *sender_bundle, const uint8_t dm_key[E2EE_KEY_BYTES],
                     uint64_t channel_id, uint64_t sender_id, ByteSlice envelope,
                     uint8_t *out_plain, size_t out_cap, size_t *out_len,
                     uint64_t *out_sender_msg_id, int64_t *out_sender_ts_ms);

// Opens a v2 DM envelope verifying expected (kind, target_message_id, author_id) in AAD
// and signature. Also accepts v1 envelopes when expected_kind == E2EE_MSG_POST && expected_target_id == 0.
ErrCode e2ee_dm_open_v2(const E2eePublicBundle *sender_bundle, const uint8_t dm_key[E2EE_KEY_BYTES],
                        uint64_t channel_id, uint64_t author_id, E2eeMsgKind expected_kind,
                        uint64_t expected_target_id, ByteSlice envelope,
                        uint8_t *out_plain, size_t out_cap, size_t *out_len,
                        uint64_t *out_sender_msg_id, int64_t *out_sender_ts_ms);

// Returns true if sender_msg_id is fresh (and records it), false if replayed/0.
bool e2ee_replay_check(E2eeReplayWindow *win, uint64_t sender_msg_id);

// --- Encrypted Personal Sync (Part 14B: Later bookmarks & Reminders) -------
// Sealed blob: version(1) + nonce(24) + ciphertext + tag(16).
#define E2EE_PERSONAL_OVERHEAD (1u + E2EE_NONCE_BYTES + E2EE_TAG_BYTES)

ErrCode e2ee_personal_seal(const E2eeIdentity *self_id, uint64_t user_id, uint64_t sync_version,
                           ByteSlice plain, uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode e2ee_personal_open(const E2eeIdentity *self_id, uint64_t user_id, uint64_t sync_version,
                           ByteSlice sealed, uint8_t *out, size_t out_cap, size_t *out_len);

// --- Client-Side Encrypted File Attachments --------------------------------

// Exact ciphertext length produced by e2ee_file_encrypt for `plain_len` bytes.
// Returns 0 on invalid/overflowing plain_len.
size_t e2ee_file_encrypted_size(size_t plain_len);

// Encrypts `plain` with a freshly generated 256-bit `out_key` and 192-bit
// secretstream `out_header`. Writes ciphertext to `out` (must hold at least
// e2ee_file_encrypted_size(plain.len) bytes).
ErrCode e2ee_file_encrypt(ByteSlice plain, uint8_t out_key[E2EE_KEY_BYTES],
                          uint8_t out_header[E2EE_FILE_HEADER_BYTES],
                          uint8_t *out, size_t out_cap, size_t *out_len);

// Decrypts and authenticates `cipher` with `key` and `header`. Verifies the
// final TAG_FINAL boundary so truncated files are rejected with ERR_CRYPTO.
ErrCode e2ee_file_decrypt(ByteSlice cipher, const uint8_t key[E2EE_KEY_BYTES],
                          const uint8_t header[E2EE_FILE_HEADER_BYTES],
                          uint8_t *out, size_t out_cap, size_t *out_len);

#endif
