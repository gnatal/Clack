#ifndef CLACK_CRYPTO_DOC_KEYS_H
#define CLACK_CRYPTO_DOC_KEYS_H

// Part 16: end-to-end encryption of channel documents (canvases, lists, the
// bookmarks bar) and of the personal sidebar layout. libsodium only.
//
// Design (documentation/protocol_v15.md, "Documents"):
//   * Each channel has a keyring of random 256-bit document keys, each with
//     a random non-zero key_id and the channel member_epoch it was made for.
//     A member who sees a newer member_epoch than the newest key's makes a
//     fresh key before writing, so people who left never read new edits.
//   * A key travels as a "share": sealed for one member with a key derived
//     from the pairwise X25519 DM key (domain-separated), AAD binding the
//     channel, sender, recipient and key_id. Only those two can open it.
//   * A document op is sealed with a document key (XChaCha20-Poly1305) and
//     signed by its author's Ed25519 identity, so a member holding the key
//     still cannot forge another member's edits, and the hub cannot reorder
//     ops between documents, channels or kinds without detection.
//
// Ids are whatever the channel binds: local user ids, or global ids and
// the crypto_id in a shared (federated) channel.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/e2ee.h"

#define DOC_KEY_BYTES          32u
// version(1) + nonce(24) + [key_id(4) + epoch(4) + key(32)] + tag(16).
#define DOC_SHARE_SEALED_BYTES (1u + 24u + 4u + 4u + DOC_KEY_BYTES + 16u)
// version(1) + nonce(24) + signature(64) + tag(16).
#define DOC_OP_OVERHEAD        (1u + 24u + 64u + 16u)
// What fits in a DOC_OP once sealed (PROTO_MAX_DOC_OP_BYTES).
#define DOC_OP_MAX_PLAIN_BYTES (16384u - DOC_OP_OVERHEAD)
// version(1) + nonce(24) + tag(16).
#define DOC_SIDEBAR_OVERHEAD   (1u + 24u + 16u)

typedef struct {
    uint32_t key_id;       // Non-zero.
    uint32_t epoch;        // The channel member_epoch it was made for.
    uint8_t key[DOC_KEY_BYTES];  // SECRET.
} DocKey;

// Where an op belongs; bound into its AAD and signature.
typedef struct {
    uint64_t channel_id;
    uint64_t doc_id;
    uint8_t doc_kind;     // ProtoDocKind.
    uint64_t author_id;
} DocOpContext;

// A fresh random key (key_id random and non-zero).
void doc_key_generate(uint32_t epoch, DocKey *out_key);
void doc_key_wipe(DocKey *key);

// Seals `key` for `recipient` (may be ourselves: our other devices).
ErrCode doc_share_seal(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *recipient,
                       uint64_t recipient_id, uint64_t channel_id, const DocKey *key, uint8_t *out, size_t out_cap,
                       size_t *out_len);
// Opens a share addressed to us. `key_id` is the one the frame carried; a
// mismatch with the sealed one is ERR_CRYPTO.
ErrCode doc_share_open(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *sender,
                       uint64_t sender_id, uint64_t channel_id, uint32_t key_id, ByteSlice sealed,
                       DocKey *out_key);

ErrCode doc_op_seal(const E2eeIdentity *author, const DocOpContext *ctx, const DocKey *key, ByteSlice plain,
                    uint8_t *out, size_t out_cap, size_t *out_len);
// Verifies the author's signature, then decrypts. ERR_CRYPTO on any mismatch.
ErrCode doc_op_open(const E2eePublicBundle *author, const DocOpContext *ctx, const DocKey *key, ByteSlice sealed,
                    uint8_t *out, size_t out_cap, size_t *out_len);

// The personal sidebar layout: sealed for ourselves (all our devices share
// the identity), bound to our id and the layout version.
ErrCode doc_sidebar_seal(const E2eeIdentity *self, uint64_t self_id, uint64_t version, ByteSlice plain,
                         uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode doc_sidebar_open(const E2eeIdentity *self, uint64_t self_id, uint64_t version, ByteSlice sealed,
                         uint8_t *out, size_t out_cap, size_t *out_len);

#endif
