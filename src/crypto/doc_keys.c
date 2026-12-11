// Part 16: document keys, key shares, sealed and signed document ops, and
// the sealed sidebar layout. See doc_keys.h for the design.

#include "crypto/doc_keys.h"

#include <sodium.h>
#include <string.h>

#include "core/endian.h"

#define DOC_WIRE_VERSION 1u
#define DOC_NONCE_BYTES  24u
#define DOC_SIG_BYTES    64u
#define DOC_SHARE_PLAIN  (4u + 4u + DOC_KEY_BYTES)

static const uint8_t DOC_SHARE_KEY_DOMAIN[] = "clack-doc-share-v1";
static const uint8_t DOC_SHARE_AAD_DOMAIN[] = "clack-doc-share-aad-v1";
static const uint8_t DOC_OP_AAD_DOMAIN[] = "clack-doc-op-v1";
static const uint8_t DOC_SIDEBAR_KEY_DOMAIN[] = "clack-sidebar-key-v1";
static const uint8_t DOC_SIDEBAR_AAD_DOMAIN[] = "clack-sidebar-aad-v1";

#define DOC_SHARE_AAD_BYTES   (sizeof(DOC_SHARE_AAD_DOMAIN) - 1u + 8u + 8u + 8u + 4u)
#define DOC_OP_AAD_BYTES      (sizeof(DOC_OP_AAD_DOMAIN) - 1u + 8u + 8u + 1u + 8u)
#define DOC_SIDEBAR_AAD_BYTES (sizeof(DOC_SIDEBAR_AAD_DOMAIN) - 1u + 8u + 8u)

// ===========================================================================
// Keys
// ===========================================================================

void doc_key_generate(uint32_t epoch, DocKey *out_key) {
    memset(out_key, 0, sizeof(*out_key));
    out_key->epoch = epoch;
    while (out_key->key_id == 0) {
        out_key->key_id = randombytes_random();
    }
    randombytes_buf(out_key->key, DOC_KEY_BYTES);
}

void doc_key_wipe(DocKey *key) {
    if (key != NULL) {
        sodium_memzero(key, sizeof(*key));
    }
}

// ===========================================================================
// Shares
// ===========================================================================

static ErrCode doc_share_key(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *peer,
                             uint64_t peer_id, uint64_t channel_id, uint8_t out[E2EE_KEY_BYTES]) {
    uint8_t dm_key[E2EE_KEY_BYTES];
    ErrCode err = e2ee_derive_dm_key(self, self_id, peer, peer_id, channel_id, dm_key);
    if (err == ERR_OK) {
        int rc = crypto_generichash_blake2b(out, E2EE_KEY_BYTES, DOC_SHARE_KEY_DOMAIN,
                                            sizeof(DOC_SHARE_KEY_DOMAIN) - 1u, dm_key, sizeof(dm_key));
        err = (rc == 0) ? ERR_OK : ERR_CRYPTO;
    }
    sodium_memzero(dm_key, sizeof(dm_key));
    return err;
}

static void doc_share_aad(uint64_t channel_id, uint64_t sender_id, uint64_t recipient_id, uint32_t key_id,
                          uint8_t out[DOC_SHARE_AAD_BYTES]) {
    size_t at = sizeof(DOC_SHARE_AAD_DOMAIN) - 1u;
    memcpy(out, DOC_SHARE_AAD_DOMAIN, at);
    clack_write_u64_le(out + at, channel_id);
    clack_write_u64_le(out + at + 8u, sender_id);
    clack_write_u64_le(out + at + 16u, recipient_id);
    clack_write_u32_le(out + at + 24u, key_id);
}

ErrCode doc_share_seal(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *recipient,
                       uint64_t recipient_id, uint64_t channel_id, const DocKey *key, uint8_t *out, size_t out_cap,
                       size_t *out_len) {
    if (self == NULL || recipient == NULL || key == NULL || out == NULL || out_len == NULL || key->key_id == 0) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < DOC_SHARE_SEALED_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t share_key[E2EE_KEY_BYTES];
    ErrCode err = doc_share_key(self, self_id, recipient, recipient_id, channel_id, share_key);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t plain[DOC_SHARE_PLAIN];
    clack_write_u32_le(plain, key->key_id);
    clack_write_u32_le(plain + 4u, key->epoch);
    memcpy(plain + 8u, key->key, DOC_KEY_BYTES);
    uint8_t aad[DOC_SHARE_AAD_BYTES];
    doc_share_aad(channel_id, self_id, recipient_id, key->key_id, aad);
    out[0] = DOC_WIRE_VERSION;
    randombytes_buf(out + 1u, DOC_NONCE_BYTES);
    size_t ct_len = 0;
    err = e2ee_aead_seal(share_key, out + 1u, bytes_make(aad, sizeof(aad)), bytes_make(plain, sizeof(plain)),
                         out + 1u + DOC_NONCE_BYTES, out_cap - 1u - DOC_NONCE_BYTES, &ct_len);
    sodium_memzero(share_key, sizeof(share_key));
    sodium_memzero(plain, sizeof(plain));
    if (err == ERR_OK) {
        *out_len = 1u + DOC_NONCE_BYTES + ct_len;
    }
    return err;
}

ErrCode doc_share_open(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *sender,
                       uint64_t sender_id, uint64_t channel_id, uint32_t key_id, ByteSlice sealed,
                       DocKey *out_key) {
    if (self == NULL || sender == NULL || out_key == NULL || sealed.ptr == NULL || key_id == 0) {
        return ERR_INVALID_ARG;
    }
    if (sealed.len != DOC_SHARE_SEALED_BYTES || sealed.ptr[0] != DOC_WIRE_VERSION) {
        return ERR_CRYPTO;
    }
    uint8_t share_key[E2EE_KEY_BYTES];
    ErrCode err = doc_share_key(self, self_id, sender, sender_id, channel_id, share_key);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t aad[DOC_SHARE_AAD_BYTES];
    doc_share_aad(channel_id, sender_id, self_id, key_id, aad);
    uint8_t plain[DOC_SHARE_PLAIN];
    size_t plain_len = 0;
    ByteSlice ct = bytes_make(sealed.ptr + 1u + DOC_NONCE_BYTES, sealed.len - 1u - DOC_NONCE_BYTES);
    err = e2ee_aead_open(share_key, sealed.ptr + 1u, bytes_make(aad, sizeof(aad)), ct, plain, sizeof(plain),
                         &plain_len);
    sodium_memzero(share_key, sizeof(share_key));
    if (err == ERR_OK && (plain_len != DOC_SHARE_PLAIN || clack_read_u32_le(plain) != key_id)) {
        err = ERR_CRYPTO;
    }
    if (err == ERR_OK) {
        out_key->key_id = key_id;
        out_key->epoch = clack_read_u32_le(plain + 4u);
        memcpy(out_key->key, plain + 8u, DOC_KEY_BYTES);
    }
    sodium_memzero(plain, sizeof(plain));
    return err;
}

// ===========================================================================
// Document ops
// ===========================================================================

static void doc_op_aad(const DocOpContext *ctx, uint8_t out[DOC_OP_AAD_BYTES]) {
    size_t at = sizeof(DOC_OP_AAD_DOMAIN) - 1u;
    memcpy(out, DOC_OP_AAD_DOMAIN, at);
    clack_write_u64_le(out + at, ctx->channel_id);
    clack_write_u64_le(out + at + 8u, ctx->doc_id);
    out[at + 16u] = ctx->doc_kind;
    clack_write_u64_le(out + at + 17u, ctx->author_id);
}

// BLAKE2b(aad || key_id || nonce || ciphertext): what the author signs.
static void doc_op_digest(const uint8_t aad[DOC_OP_AAD_BYTES], uint32_t key_id, const uint8_t *nonce,
                          ByteSlice ct, uint8_t out[32]) {
    uint8_t key_id_le[4];
    clack_write_u32_le(key_id_le, key_id);
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, 32u);
    crypto_generichash_update(&st, aad, DOC_OP_AAD_BYTES);
    crypto_generichash_update(&st, key_id_le, sizeof(key_id_le));
    crypto_generichash_update(&st, nonce, DOC_NONCE_BYTES);
    crypto_generichash_update(&st, ct.ptr, ct.len);
    crypto_generichash_final(&st, out, 32u);
}

ErrCode doc_op_seal(const E2eeIdentity *author, const DocOpContext *ctx, const DocKey *key, ByteSlice plain,
                    uint8_t *out, size_t out_cap, size_t *out_len) {
    if (author == NULL || ctx == NULL || key == NULL || out == NULL || out_len == NULL || plain.ptr == NULL ||
        plain.len == 0) {
        return ERR_INVALID_ARG;
    }
    if (plain.len > DOC_OP_MAX_PLAIN_BYTES) {
        return ERR_TOO_LARGE;
    }
    if (out_cap < plain.len + DOC_OP_OVERHEAD) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t aad[DOC_OP_AAD_BYTES];
    doc_op_aad(ctx, aad);
    uint8_t *nonce = out + 1u;
    uint8_t *sig = out + 1u + DOC_NONCE_BYTES;
    uint8_t *ct = sig + DOC_SIG_BYTES;
    out[0] = DOC_WIRE_VERSION;
    randombytes_buf(nonce, DOC_NONCE_BYTES);
    size_t ct_len = 0;
    size_t header = 1u + DOC_NONCE_BYTES + DOC_SIG_BYTES;
    ErrCode err = e2ee_aead_seal(key->key, nonce, bytes_make(aad, sizeof(aad)), plain, ct, out_cap - header, &ct_len);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t digest[32];
    doc_op_digest(aad, key->key_id, nonce, bytes_make(ct, ct_len), digest);
    crypto_sign_detached(sig, NULL, digest, sizeof(digest), author->ed25519_sk);
    *out_len = header + ct_len;
    return ERR_OK;
}

ErrCode doc_op_open(const E2eePublicBundle *author, const DocOpContext *ctx, const DocKey *key, ByteSlice sealed,
                    uint8_t *out, size_t out_cap, size_t *out_len) {
    if (author == NULL || ctx == NULL || key == NULL || out == NULL || out_len == NULL || sealed.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t header = 1u + DOC_NONCE_BYTES + DOC_SIG_BYTES;
    if (sealed.len <= header + 16u || sealed.ptr[0] != DOC_WIRE_VERSION) {
        return ERR_CRYPTO;
    }
    uint8_t aad[DOC_OP_AAD_BYTES];
    doc_op_aad(ctx, aad);
    const uint8_t *nonce = sealed.ptr + 1u;
    const uint8_t *sig = nonce + DOC_NONCE_BYTES;
    ByteSlice ct = bytes_make(sealed.ptr + header, sealed.len - header);
    uint8_t digest[32];
    doc_op_digest(aad, key->key_id, nonce, ct, digest);
    if (crypto_sign_verify_detached(sig, digest, sizeof(digest), author->ed25519_pk) != 0) {
        return ERR_CRYPTO;
    }
    return e2ee_aead_open(key->key, nonce, bytes_make(aad, sizeof(aad)), ct, out, out_cap, out_len);
}

// ===========================================================================
// Sidebar layout
// ===========================================================================

static ErrCode doc_sidebar_key(const E2eeIdentity *self, uint64_t self_id, uint8_t out[E2EE_KEY_BYTES]) {
    uint8_t input[sizeof(DOC_SIDEBAR_KEY_DOMAIN) - 1u + 8u];
    memcpy(input, DOC_SIDEBAR_KEY_DOMAIN, sizeof(DOC_SIDEBAR_KEY_DOMAIN) - 1u);
    clack_write_u64_le(input + sizeof(DOC_SIDEBAR_KEY_DOMAIN) - 1u, self_id);
    int rc = crypto_generichash_blake2b(out, E2EE_KEY_BYTES, input, sizeof(input), self->x25519_sk,
                                        E2EE_X25519_SK_BYTES);
    return (rc == 0) ? ERR_OK : ERR_CRYPTO;
}

static void doc_sidebar_aad(uint64_t self_id, uint64_t version, uint8_t out[DOC_SIDEBAR_AAD_BYTES]) {
    size_t at = sizeof(DOC_SIDEBAR_AAD_DOMAIN) - 1u;
    memcpy(out, DOC_SIDEBAR_AAD_DOMAIN, at);
    clack_write_u64_le(out + at, self_id);
    clack_write_u64_le(out + at + 8u, version);
}

ErrCode doc_sidebar_seal(const E2eeIdentity *self, uint64_t self_id, uint64_t version, ByteSlice plain,
                         uint8_t *out, size_t out_cap, size_t *out_len) {
    if (self == NULL || self_id == 0 || version == 0 || plain.ptr == NULL || plain.len == 0 || out == NULL ||
        out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < DOC_SIDEBAR_OVERHEAD || plain.len > out_cap - DOC_SIDEBAR_OVERHEAD) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t key[E2EE_KEY_BYTES];
    ErrCode err = doc_sidebar_key(self, self_id, key);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t aad[DOC_SIDEBAR_AAD_BYTES];
    doc_sidebar_aad(self_id, version, aad);
    out[0] = DOC_WIRE_VERSION;
    randombytes_buf(out + 1u, DOC_NONCE_BYTES);
    size_t ct_len = 0;
    err = e2ee_aead_seal(key, out + 1u, bytes_make(aad, sizeof(aad)), plain, out + 1u + DOC_NONCE_BYTES,
                         out_cap - 1u - DOC_NONCE_BYTES, &ct_len);
    sodium_memzero(key, sizeof(key));
    if (err == ERR_OK) {
        *out_len = 1u + DOC_NONCE_BYTES + ct_len;
    }
    return err;
}

ErrCode doc_sidebar_open(const E2eeIdentity *self, uint64_t self_id, uint64_t version, ByteSlice sealed,
                         uint8_t *out, size_t out_cap, size_t *out_len) {
    if (self == NULL || self_id == 0 || version == 0 || sealed.ptr == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (sealed.len <= DOC_SIDEBAR_OVERHEAD || sealed.ptr[0] != DOC_WIRE_VERSION) {
        return ERR_CRYPTO;
    }
    uint8_t key[E2EE_KEY_BYTES];
    ErrCode err = doc_sidebar_key(self, self_id, key);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t aad[DOC_SIDEBAR_AAD_BYTES];
    doc_sidebar_aad(self_id, version, aad);
    ByteSlice ct = bytes_make(sealed.ptr + 1u + DOC_NONCE_BYTES, sealed.len - 1u - DOC_NONCE_BYTES);
    err = e2ee_aead_open(key, sealed.ptr + 1u, bytes_make(aad, sizeof(aad)), ct, out, out_cap, out_len);
    sodium_memzero(key, sizeof(key));
    return err;
}
