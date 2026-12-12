#include "crypto/e2ee.h"

#include <sodium.h>
#include <stdio.h>
#include <string.h>

#include "core/endian.h"

_Static_assert(E2EE_ED25519_PK_BYTES == crypto_sign_PUBLICKEYBYTES, "ed25519 pk size");
_Static_assert(E2EE_ED25519_SK_BYTES == crypto_sign_SECRETKEYBYTES, "ed25519 sk size");
_Static_assert(E2EE_X25519_PK_BYTES == crypto_scalarmult_curve25519_BYTES, "x25519 pk size");
_Static_assert(E2EE_X25519_SK_BYTES == crypto_scalarmult_curve25519_SCALARBYTES, "x25519 sk size");
_Static_assert(E2EE_SIG_BYTES == crypto_sign_BYTES, "sig size");
_Static_assert(E2EE_KEY_BYTES == crypto_aead_xchacha20poly1305_ietf_KEYBYTES, "aead key size");
_Static_assert(E2EE_NONCE_BYTES == crypto_aead_xchacha20poly1305_ietf_NPUBBYTES, "aead nonce size");
_Static_assert(E2EE_TAG_BYTES == crypto_aead_xchacha20poly1305_ietf_ABYTES, "aead tag size");
_Static_assert(E2EE_SALT_BYTES == crypto_pwhash_SALTBYTES, "argon2 salt size");
_Static_assert(E2EE_FILE_HEADER_BYTES == crypto_secretstream_xchacha20poly1305_HEADERBYTES,
               "file stream header size");
_Static_assert(E2EE_FILE_CHUNK_ABYTES == crypto_secretstream_xchacha20poly1305_ABYTES,
               "file stream chunk overhead");

#define E2EE_SEALED_VERSION      1u
#define E2EE_ENVELOPE_VERSION    1u
#define E2EE_ENVELOPE_VERSION_V2 2u
#define E2EE_PAYLOAD_VERSION     1u
#define E2EE_PAYLOAD_VERSION_V2  2u
#define E2EE_PAYLOAD_VERSION_V3  3u
#define E2EE_PAYLOAD_FLAG_ATT    0x01u
#define E2EE_PAYLOAD_FLAG_BCAST  0x02u

static const uint8_t E2EE_BUNDLE_DOMAIN[] = "clack-e2ee-id-v1";
static const uint8_t E2EE_DM_KEY_DOMAIN[] = "clack-dm-key-v1";
static const uint8_t E2EE_AAD_DOMAIN[]    = "clack-dm-v1";
static const uint8_t E2EE_AAD_V2_DOMAIN[] = "clack-dm-v2";
static const uint8_t E2EE_SAFETY_DOMAIN[] = "clack-safety-number-v1";

_Static_assert(sizeof(E2EE_AAD_DOMAIN) - 1u + 32u == E2EE_AAD_BYTES, "aad byte size");
_Static_assert(sizeof(E2EE_AAD_V2_DOMAIN) - 1u + 41u == E2EE_AAD_V2_BYTES, "aad v2 byte size");

// ===========================================================================
// Helpers
// ===========================================================================

static bool is_all_zero(const uint8_t *buf, size_t len) {
    uint8_t acc = 0;
    for (size_t i = 0; i < len; i++) {
        acc |= buf[i];
    }
    return acc == 0;
}

static void bundle_sign_msg(const uint8_t ed_pk[E2EE_ED25519_PK_BYTES],
                            const uint8_t x_pk[E2EE_X25519_PK_BYTES],
                            uint8_t out[sizeof(E2EE_BUNDLE_DOMAIN) - 1u +
                                        E2EE_ED25519_PK_BYTES + E2EE_X25519_PK_BYTES]) {
    size_t dlen = sizeof(E2EE_BUNDLE_DOMAIN) - 1u;
    memcpy(out, E2EE_BUNDLE_DOMAIN, dlen);
    memcpy(out + dlen, ed_pk, E2EE_ED25519_PK_BYTES);
    memcpy(out + dlen + E2EE_ED25519_PK_BYTES, x_pk, E2EE_X25519_PK_BYTES);
}

static void kdf_cost_params(E2eeKdfCost cost, uint64_t *out_ops, size_t *out_mem) {
    switch (cost) {
    case E2EE_KDF_MIN:
        *out_ops = crypto_pwhash_OPSLIMIT_MIN;
        *out_mem = crypto_pwhash_MEMLIMIT_MIN;
        return;
    case E2EE_KDF_INTERACTIVE:
        *out_ops = crypto_pwhash_OPSLIMIT_INTERACTIVE;
        *out_mem = crypto_pwhash_MEMLIMIT_INTERACTIVE;
        return;
    }
    *out_ops = crypto_pwhash_OPSLIMIT_INTERACTIVE;
    *out_mem = crypto_pwhash_MEMLIMIT_INTERACTIVE;
}

// ===========================================================================
// Device Identity & Argon2id At-Rest Sealing
// ===========================================================================

ErrCode e2ee_identity_generate(E2eeIdentity *out_id) {
    if (out_id == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out_id, 0, sizeof(*out_id));
    if (crypto_sign_keypair(out_id->pub.ed25519_pk, out_id->ed25519_sk) != 0) {
        e2ee_identity_wipe(out_id);
        return ERR_CRYPTO;
    }
    if (crypto_box_keypair(out_id->pub.x25519_pk, out_id->x25519_sk) != 0) {
        e2ee_identity_wipe(out_id);
        return ERR_CRYPTO;
    }
    uint8_t msg[sizeof(E2EE_BUNDLE_DOMAIN) - 1u + E2EE_ED25519_PK_BYTES + E2EE_X25519_PK_BYTES];
    bundle_sign_msg(out_id->pub.ed25519_pk, out_id->pub.x25519_pk, msg);
    crypto_sign_detached(out_id->pub.signature, NULL, msg, sizeof(msg), out_id->ed25519_sk);
    return ERR_OK;
}

bool e2ee_bundle_verify(const E2eePublicBundle *bundle) {
    if (bundle == NULL) {
        return false;
    }
    if (is_all_zero(bundle->ed25519_pk, E2EE_ED25519_PK_BYTES) ||
        is_all_zero(bundle->x25519_pk, E2EE_X25519_PK_BYTES)) {
        return false;
    }
    uint8_t msg[sizeof(E2EE_BUNDLE_DOMAIN) - 1u + E2EE_ED25519_PK_BYTES + E2EE_X25519_PK_BYTES];
    bundle_sign_msg(bundle->ed25519_pk, bundle->x25519_pk, msg);
    return crypto_sign_verify_detached(bundle->signature, msg, sizeof(msg), bundle->ed25519_pk) == 0;
}

void e2ee_identity_wipe(E2eeIdentity *id) {
    if (id != NULL) {
        sodium_memzero(id, sizeof(*id));
    }
}

ErrCode e2ee_argon2id_derive(ByteSlice passphrase, const uint8_t salt[E2EE_SALT_BYTES],
                             uint64_t opslimit, size_t memlimit,
                             uint8_t out_key[E2EE_KEY_BYTES]) {
    if ((passphrase.ptr == NULL && passphrase.len > 0) || salt == NULL || out_key == NULL) {
        return ERR_INVALID_ARG;
    }
    static const char EMPTY[1] = {0};
    const char *pw = (passphrase.ptr != NULL) ? (const char *)passphrase.ptr : EMPTY;
    int rc = crypto_pwhash(out_key, E2EE_KEY_BYTES, pw, (unsigned long long)passphrase.len, salt,
                           (unsigned long long)opslimit, memlimit, crypto_pwhash_ALG_ARGON2ID13);
    if (rc != 0) {
        sodium_memzero(out_key, E2EE_KEY_BYTES);
        return ERR_CRYPTO;
    }
    return ERR_OK;
}

ErrCode e2ee_identity_seal(const E2eeIdentity *id, ByteSlice passphrase, E2eeKdfCost cost,
                           uint8_t *out, size_t out_cap, size_t *out_len) {
    if (id == NULL || out == NULL || out_len == NULL || (passphrase.ptr == NULL && passphrase.len > 0)) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < E2EE_SEALED_IDENTITY_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t salt[E2EE_SALT_BYTES];
    uint8_t nonce[E2EE_NONCE_BYTES];
    uint8_t kek[E2EE_KEY_BYTES];
    uint8_t secret_plain[E2EE_ED25519_SK_BYTES + E2EE_X25519_SK_BYTES];
    ErrCode err = ERR_OK;

    randombytes_buf(salt, sizeof(salt));
    randombytes_buf(nonce, sizeof(nonce));

    uint64_t ops = 0;
    size_t mem = 0;
    kdf_cost_params(cost, &ops, &mem);
    err = e2ee_argon2id_derive(passphrase, salt, ops, mem, kek);
    if (err != ERR_OK) {
        goto cleanup;
    }

    out[0] = E2EE_SEALED_VERSION;
    out[1] = (uint8_t)cost;
    memcpy(out + 2u, salt, E2EE_SALT_BYTES);
    memcpy(out + 2u + E2EE_SALT_BYTES, nonce, E2EE_NONCE_BYTES);

    memcpy(secret_plain, id->ed25519_sk, E2EE_ED25519_SK_BYTES);
    memcpy(secret_plain + E2EE_ED25519_SK_BYTES, id->x25519_sk, E2EE_X25519_SK_BYTES);

    size_t ct_len = 0;
    ByteSlice aad = bytes_make(out, 2u + E2EE_SALT_BYTES);
    err = e2ee_aead_seal(kek, nonce, aad, bytes_make(secret_plain, sizeof(secret_plain)),
                         out + 2u + E2EE_SALT_BYTES + E2EE_NONCE_BYTES,
                         sizeof(secret_plain) + E2EE_TAG_BYTES, &ct_len);
    if (err == ERR_OK) {
        *out_len = 2u + E2EE_SALT_BYTES + E2EE_NONCE_BYTES + ct_len;
    }

cleanup:
    sodium_memzero(kek, sizeof(kek));
    sodium_memzero(secret_plain, sizeof(secret_plain));
    return err;
}

ErrCode e2ee_identity_from_secrets(const uint8_t secrets[E2EE_IDENTITY_SECRETS_BYTES], E2eeIdentity *out_id) {
    if (secrets == NULL || out_id == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out_id, 0, sizeof(*out_id));
    memcpy(out_id->ed25519_sk, secrets, E2EE_ED25519_SK_BYTES);
    memcpy(out_id->x25519_sk, secrets + E2EE_ED25519_SK_BYTES, E2EE_X25519_SK_BYTES);
    if (crypto_sign_ed25519_sk_to_pk(out_id->pub.ed25519_pk, out_id->ed25519_sk) != 0 ||
        crypto_scalarmult_curve25519_base(out_id->pub.x25519_pk, out_id->x25519_sk) != 0) {
        e2ee_identity_wipe(out_id);
        return ERR_CRYPTO;
    }
    uint8_t msg[sizeof(E2EE_BUNDLE_DOMAIN) - 1u + E2EE_ED25519_PK_BYTES + E2EE_X25519_PK_BYTES];
    bundle_sign_msg(out_id->pub.ed25519_pk, out_id->pub.x25519_pk, msg);
    crypto_sign_detached(out_id->pub.signature, NULL, msg, sizeof(msg), out_id->ed25519_sk);
    if (!e2ee_bundle_verify(&out_id->pub)) {
        e2ee_identity_wipe(out_id);
        return ERR_CRYPTO;
    }
    return ERR_OK;
}

ErrCode e2ee_identity_open(ByteSlice sealed, ByteSlice passphrase, E2eeIdentity *out_id) {
    if (out_id == NULL || sealed.ptr == NULL || (passphrase.ptr == NULL && passphrase.len > 0)) {
        return ERR_INVALID_ARG;
    }
    memset(out_id, 0, sizeof(*out_id));
    if (sealed.len != E2EE_SEALED_IDENTITY_BYTES || sealed.ptr[0] != E2EE_SEALED_VERSION) {
        return ERR_CRYPTO;
    }
    uint8_t cost_raw = sealed.ptr[1];
    if (cost_raw != (uint8_t)E2EE_KDF_INTERACTIVE && cost_raw != (uint8_t)E2EE_KDF_MIN) {
        return ERR_CRYPTO;
    }
    const uint8_t *salt = sealed.ptr + 2u;
    const uint8_t *nonce = salt + E2EE_SALT_BYTES;
    const uint8_t *cipher = nonce + E2EE_NONCE_BYTES;
    size_t cipher_len = sealed.len - (2u + E2EE_SALT_BYTES + E2EE_NONCE_BYTES);

    uint8_t kek[E2EE_KEY_BYTES];
    uint8_t secret_plain[E2EE_ED25519_SK_BYTES + E2EE_X25519_SK_BYTES];
    uint64_t ops = 0;
    size_t mem = 0;
    kdf_cost_params((E2eeKdfCost)cost_raw, &ops, &mem);

    ErrCode err = e2ee_argon2id_derive(passphrase, salt, ops, mem, kek);
    if (err != ERR_OK) {
        goto cleanup;
    }
    size_t plain_len = 0;
    ByteSlice aad = bytes_make(sealed.ptr, 2u + E2EE_SALT_BYTES);
    err = e2ee_aead_open(kek, nonce, aad, bytes_make(cipher, cipher_len),
                         secret_plain, sizeof(secret_plain), &plain_len);
    if (err != ERR_OK || plain_len != sizeof(secret_plain)) {
        err = ERR_CRYPTO;
        goto cleanup;
    }

    err = e2ee_identity_from_secrets(secret_plain, out_id);

cleanup:
    sodium_memzero(kek, sizeof(kek));
    sodium_memzero(secret_plain, sizeof(secret_plain));
    if (err != ERR_OK) {
        e2ee_identity_wipe(out_id);
    }
    return err;
}

// ===========================================================================
// Key Exchange & Safety Numbers
// ===========================================================================

ErrCode e2ee_x25519_shared_secret(const uint8_t my_sk[E2EE_X25519_SK_BYTES],
                                  const uint8_t peer_pk[E2EE_X25519_PK_BYTES],
                                  uint8_t out_shared[E2EE_KEY_BYTES]) {
    if (my_sk == NULL || peer_pk == NULL || out_shared == NULL) {
        return ERR_INVALID_ARG;
    }
    // crypto_scalarmult_curve25519 returns -1 if the resulting shared secret
    // is all zeros (low-order / contributory-free peer point).
    if (crypto_scalarmult_curve25519(out_shared, my_sk, peer_pk) != 0) {
        sodium_memzero(out_shared, E2EE_KEY_BYTES);
        return ERR_CRYPTO;
    }
    return ERR_OK;
}

ErrCode e2ee_derive_dm_key(const E2eeIdentity *self_id, uint64_t self_user_id,
                           const E2eePublicBundle *peer_bundle, uint64_t peer_user_id,
                           uint64_t channel_id, uint8_t out_key[E2EE_KEY_BYTES]) {
    if (self_id == NULL || peer_bundle == NULL || out_key == NULL ||
        self_user_id == 0 || peer_user_id == 0 || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    if (!e2ee_bundle_verify(&self_id->pub) || !e2ee_bundle_verify(peer_bundle)) {
        return ERR_CRYPTO;
    }
    uint8_t shared[E2EE_KEY_BYTES];
    ErrCode err = e2ee_x25519_shared_secret(self_id->x25519_sk, peer_bundle->x25519_pk, shared);
    if (err != ERR_OK) {
        return err;
    }

    // Order the two participants canonically by (user_id, ed25519_pk) so Alice
    // and Bob always hash the exact same transcript.
    bool self_first = (self_user_id < peer_user_id) ||
                      (self_user_id == peer_user_id &&
                       memcmp(self_id->pub.ed25519_pk, peer_bundle->ed25519_pk,
                              E2EE_ED25519_PK_BYTES) <= 0);
    uint64_t lo_uid = self_first ? self_user_id : peer_user_id;
    uint64_t hi_uid = self_first ? peer_user_id : self_user_id;
    const E2eePublicBundle *lo_pub = self_first ? &self_id->pub : peer_bundle;
    const E2eePublicBundle *hi_pub = self_first ? peer_bundle : &self_id->pub;

    uint8_t le_buf[8];
    crypto_generichash_state st;
    crypto_generichash_init(&st, shared, sizeof(shared), E2EE_KEY_BYTES);
    crypto_generichash_update(&st, E2EE_DM_KEY_DOMAIN, sizeof(E2EE_DM_KEY_DOMAIN) - 1u);
    clack_write_u64_le(le_buf, channel_id);
    crypto_generichash_update(&st, le_buf, 8u);
    clack_write_u64_le(le_buf, lo_uid);
    crypto_generichash_update(&st, le_buf, 8u);
    crypto_generichash_update(&st, lo_pub->ed25519_pk, E2EE_ED25519_PK_BYTES);
    crypto_generichash_update(&st, lo_pub->x25519_pk, E2EE_X25519_PK_BYTES);
    clack_write_u64_le(le_buf, hi_uid);
    crypto_generichash_update(&st, le_buf, 8u);
    crypto_generichash_update(&st, hi_pub->ed25519_pk, E2EE_ED25519_PK_BYTES);
    crypto_generichash_update(&st, hi_pub->x25519_pk, E2EE_X25519_PK_BYTES);
    crypto_generichash_final(&st, out_key, E2EE_KEY_BYTES);

    sodium_memzero(shared, sizeof(shared));
    sodium_memzero(&st, sizeof(st));
    return ERR_OK;
}

void e2ee_safety_number(uint64_t user_a, const uint8_t ed25519_a[E2EE_ED25519_PK_BYTES],
                        uint64_t user_b, const uint8_t ed25519_b[E2EE_ED25519_PK_BYTES],
                        char out[E2EE_SAFETY_NUMBER_CHARS]) {
    if (ed25519_a == NULL || ed25519_b == NULL || out == NULL) {
        return;
    }
    int cmp = memcmp(ed25519_a, ed25519_b, E2EE_ED25519_PK_BYTES);
    bool a_first = (cmp < 0) || (cmp == 0 && user_a <= user_b);
    uint64_t lo_uid = a_first ? user_a : user_b;
    uint64_t hi_uid = a_first ? user_b : user_a;
    const uint8_t *lo_pk = a_first ? ed25519_a : ed25519_b;
    const uint8_t *hi_pk = a_first ? ed25519_b : ed25519_a;

    uint8_t digest[60] = {0};
    uint8_t le_buf[8];
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, sizeof(digest));
    crypto_generichash_update(&st, E2EE_SAFETY_DOMAIN, sizeof(E2EE_SAFETY_DOMAIN) - 1u);
    clack_write_u64_le(le_buf, lo_uid);
    crypto_generichash_update(&st, le_buf, 8u);
    crypto_generichash_update(&st, lo_pk, E2EE_ED25519_PK_BYTES);
    clack_write_u64_le(le_buf, hi_uid);
    crypto_generichash_update(&st, le_buf, 8u);
    crypto_generichash_update(&st, hi_pk, E2EE_ED25519_PK_BYTES);
    crypto_generichash_final(&st, digest, sizeof(digest));

    // 12 groups of 5 decimal digits (each derived from 5 bytes -> 40 bits mod 100000).
    size_t pos = 0;
    for (size_t g = 0; g < 12u; g++) {
        uint64_t val = 0;
        for (size_t b = 0; b < 5u; b++) {
            val = (val << 8) | digest[g * 5u + b];
        }
        const char *sep = (g == 0u) ? "" : " ";
        int n = snprintf(out + pos, E2EE_SAFETY_NUMBER_CHARS - pos, "%s%05u",
                         sep, (unsigned)(val % 100000ull));
        if (n < 0 || (size_t)n >= E2EE_SAFETY_NUMBER_CHARS - pos) {
            break;
        }
        pos += (size_t)n;
    }
    out[E2EE_SAFETY_NUMBER_CHARS - 1u] = '\0';
}

void e2ee_key_fingerprint(const uint8_t ed25519_pk[E2EE_ED25519_PK_BYTES],
                          char out[E2EE_FINGERPRINT_CHARS]) {
    static const char HEX[] = "0123456789abcdef";
    uint8_t digest[16] = {0};
    crypto_generichash(digest, sizeof(digest), ed25519_pk, E2EE_ED25519_PK_BYTES, NULL, 0);
    size_t pos = 0;
    for (size_t i = 0; i < sizeof(digest); i++) {
        if (i > 0u && i % 2u == 0u) {
            out[pos++] = ' ';
        }
        out[pos++] = HEX[digest[i] >> 4];
        out[pos++] = HEX[digest[i] & 0x0Fu];
    }
    out[pos] = '\0';
}

// ===========================================================================
// Raw XChaCha20-Poly1305 AEAD & AAD Binding
// ===========================================================================

void e2ee_aad_build(uint64_t channel_id, uint64_t sender_id, uint64_t message_id,
                    int64_t timestamp_ms, uint8_t out_aad[E2EE_AAD_BYTES]) {
    size_t dlen = sizeof(E2EE_AAD_DOMAIN) - 1u;
    memcpy(out_aad, E2EE_AAD_DOMAIN, dlen);
    clack_write_u64_le(out_aad + dlen + 0u, channel_id);
    clack_write_u64_le(out_aad + dlen + 8u, sender_id);
    clack_write_u64_le(out_aad + dlen + 16u, message_id);
    clack_write_u64_le(out_aad + dlen + 24u, (uint64_t)timestamp_ms);
}

void e2ee_aad_v2_build(uint64_t channel_id, uint64_t author_id, uint64_t message_id,
                       int64_t timestamp_ms, E2eeMsgKind kind, uint64_t target_message_id,
                       uint8_t out_aad[E2EE_AAD_V2_BYTES]) {
    size_t dlen = sizeof(E2EE_AAD_V2_DOMAIN) - 1u;
    memcpy(out_aad, E2EE_AAD_V2_DOMAIN, dlen);
    clack_write_u64_le(out_aad + dlen + 0u, channel_id);
    clack_write_u64_le(out_aad + dlen + 8u, author_id);
    clack_write_u64_le(out_aad + dlen + 16u, message_id);
    clack_write_u64_le(out_aad + dlen + 24u, (uint64_t)timestamp_ms);
    out_aad[dlen + 32u] = (uint8_t)kind;
    clack_write_u64_le(out_aad + dlen + 33u, target_message_id);
}

ErrCode e2ee_aead_seal(const uint8_t key[E2EE_KEY_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                       ByteSlice aad, ByteSlice plain,
                       uint8_t *out, size_t out_cap, size_t *out_len) {
    if (key == NULL || nonce == NULL || out == NULL || out_len == NULL ||
        (aad.ptr == NULL && aad.len > 0) || (plain.ptr == NULL && plain.len > 0)) {
        return ERR_INVALID_ARG;
    }
    if (plain.len > SIZE_MAX - E2EE_TAG_BYTES || out_cap < plain.len + E2EE_TAG_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    unsigned long long ct_len = 0;
    int rc = crypto_aead_xchacha20poly1305_ietf_encrypt(
        out, &ct_len, plain.ptr, (unsigned long long)plain.len,
        aad.ptr, (unsigned long long)aad.len, NULL, nonce, key);
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    *out_len = (size_t)ct_len;
    return ERR_OK;
}

ErrCode e2ee_aead_open(const uint8_t key[E2EE_KEY_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                       ByteSlice aad, ByteSlice cipher,
                       uint8_t *out, size_t out_cap, size_t *out_len) {
    if (key == NULL || nonce == NULL || out == NULL || out_len == NULL ||
        (aad.ptr == NULL && aad.len > 0) || (cipher.ptr == NULL && cipher.len > 0)) {
        return ERR_INVALID_ARG;
    }
    if (cipher.len < E2EE_TAG_BYTES) {
        return ERR_CRYPTO;
    }
    size_t expected_plain = cipher.len - E2EE_TAG_BYTES;
    if (out_cap < expected_plain) {
        return ERR_BUFFER_TOO_SMALL;
    }
    unsigned long long pt_len = 0;
    int rc = crypto_aead_xchacha20poly1305_ietf_decrypt(
        out, &pt_len, NULL, cipher.ptr, (unsigned long long)cipher.len,
        aad.ptr, (unsigned long long)aad.len, nonce, key);
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    *out_len = (size_t)pt_len;
    return ERR_OK;
}

// ===========================================================================
// Inner DM Plaintext Payload Serialization
// ===========================================================================

static bool e2ee_msg_kind_is_valid(uint8_t raw) {
    return raw == (uint8_t)E2EE_MSG_POST || raw == (uint8_t)E2EE_MSG_EDIT ||
           raw == (uint8_t)E2EE_MSG_DELETE;
}

static size_t e2ee_write_attachment_inner(uint8_t *dst, const Attachment *a) {
    size_t pos = 0;
    memcpy(dst + pos, a->e2ee.file_key, ATTACH_FILE_KEY_BYTES);
    pos += ATTACH_FILE_KEY_BYTES;
    memcpy(dst + pos, a->e2ee.file_header, ATTACH_FILE_HEADER_BYTES);
    pos += ATTACH_FILE_HEADER_BYTES;
    memcpy(dst + pos, a->e2ee.cipher_sha256, ATTACH_SHA256_BYTES);
    pos += ATTACH_SHA256_BYTES;
    memcpy(dst + pos, a->sha256, ATTACH_SHA256_BYTES);
    pos += ATTACH_SHA256_BYTES;
    clack_write_u64_le(dst + pos, a->e2ee.cipher_size);
    pos += 8u;
    clack_write_u64_le(dst + pos, a->size);
    pos += 8u;
    dst[pos++] = (uint8_t)a->kind;
    clack_write_u16_le(dst + pos, a->width);
    pos += 2u;
    clack_write_u16_le(dst + pos, a->height);
    pos += 2u;
    clack_write_u32_le(dst + pos, a->duration_ms);
    pos += 4u;
    dst[pos++] = a->name_len;
    memcpy(dst + pos, a->name, a->name_len);
    pos += a->name_len;
    return pos;
}

static ErrCode e2ee_read_attachment_inner(ByteSlice data, size_t *pos_io, Attachment *out_att) {
    size_t pos = *pos_io;
    size_t fixed_att = E2EE_ATTACHMENT_INNER_MAX - ATTACH_MAX_NAME_BYTES;
    if (data.len - pos < fixed_att) {
        return ERR_MALFORMED_PACKET;
    }
    Attachment att = {0};
    att.e2ee.is_encrypted = true;
    memcpy(att.e2ee.file_key, data.ptr + pos, ATTACH_FILE_KEY_BYTES);
    pos += ATTACH_FILE_KEY_BYTES;
    memcpy(att.e2ee.file_header, data.ptr + pos, ATTACH_FILE_HEADER_BYTES);
    pos += ATTACH_FILE_HEADER_BYTES;
    memcpy(att.e2ee.cipher_sha256, data.ptr + pos, ATTACH_SHA256_BYTES);
    pos += ATTACH_SHA256_BYTES;
    memcpy(att.sha256, data.ptr + pos, ATTACH_SHA256_BYTES);
    pos += ATTACH_SHA256_BYTES;
    att.e2ee.cipher_size = clack_read_u64_le(data.ptr + pos);
    pos += 8u;
    att.size = clack_read_u64_le(data.ptr + pos);
    pos += 8u;
    uint8_t kind = data.ptr[pos++];
    att.width = clack_read_u16_le(data.ptr + pos);
    pos += 2u;
    att.height = clack_read_u16_le(data.ptr + pos);
    pos += 2u;
    att.duration_ms = clack_read_u32_le(data.ptr + pos);
    pos += 4u;
    uint8_t name_len = data.ptr[pos++];
    if (!attach_kind_is_valid(kind) || name_len == 0 || name_len > ATTACH_MAX_NAME_BYTES ||
        data.len - pos < (size_t)name_len) {
        return ERR_MALFORMED_PACKET;
    }
    att.kind = (AttachKind)kind;
    StrSlice name = str_make((const char *)(data.ptr + pos), name_len);
    pos += name_len;
    if (!attachment_set_name(&att, name) || !attachment_is_valid(&att) ||
        att.e2ee.cipher_size == 0 || att.e2ee.cipher_size > ATTACH_MAX_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    *out_att = att;
    *pos_io = pos;
    return ERR_OK;
}

const Attachment *e2ee_payload_attachment(const E2eeDmPayload *p, uint8_t index) {
    if (p == NULL || index >= p->attachment_count) {
        return NULL;
    }
    return (index == 0u) ? &p->attachment : &p->extra_attachments[index - 1u];
}

static bool e2ee_att_is_encryptable(const Attachment *a) {
    return a != NULL && attachment_is_valid(a) && a->e2ee.is_encrypted &&
           a->e2ee.cipher_size > 0 && a->e2ee.cipher_size <= ATTACH_MAX_BYTES;
}

ErrCode e2ee_payload_encode_v2(const E2eePayloadInput *input,
                               uint8_t *out, size_t out_cap, size_t *out_len) {
    if (input == NULL || out == NULL || out_len == NULL ||
        (input->text.ptr == NULL && input->text.len > 0) ||
        !e2ee_msg_kind_is_valid((uint8_t)input->kind)) {
        return ERR_INVALID_ARG;
    }
    if (input->text.len > E2EE_MAX_TEXT_BYTES ||
        input->extra_attachment_count >= ATTACH_MAX_PER_MESSAGE ||
        (input->extra_attachment_count > 0 &&
         (input->attachment == NULL || input->extra_attachments == NULL))) {
        return ERR_INVALID_ARG;
    }
    if (input->text.len > 0 &&
        (!utf8_is_valid(input->text.ptr, input->text.len) || str_has_control_chars(input->text, true))) {
        return ERR_INVALID_UTF8;
    }
    switch (input->kind) {
    case E2EE_MSG_POST:
        if (input->target_message_id != 0 ||
            (input->broadcast_to_channel && input->parent_id == 0) ||
            (input->text.len == 0 && input->attachment == NULL)) {
            return ERR_INVALID_ARG;
        }
        break;
    case E2EE_MSG_EDIT:
        if (input->target_message_id == 0 || input->parent_id != 0 ||
            input->broadcast_to_channel || input->attachment != NULL ||
            input->extra_attachment_count != 0 || input->text.len == 0) {
            return ERR_INVALID_ARG;
        }
        break;
    case E2EE_MSG_DELETE:
        if (input->target_message_id == 0 || input->parent_id != 0 ||
            input->broadcast_to_channel || input->attachment != NULL ||
            input->extra_attachment_count != 0 || input->text.len != 0) {
            return ERR_INVALID_ARG;
        }
        break;
    }
    bool is_v3 = input->extra_attachment_count > 0;
    size_t att_fixed = E2EE_ATTACHMENT_INNER_MAX - ATTACH_MAX_NAME_BYTES;
    size_t needed = 21u + input->text.len + (is_v3 ? 1u : 0u);
    if (input->attachment != NULL) {
        if (!e2ee_att_is_encryptable(input->attachment)) {
            return ERR_INVALID_ARG;
        }
        needed += att_fixed + input->attachment->name_len;
    }
    for (uint8_t i = 0; i < input->extra_attachment_count; i++) {
        if (!e2ee_att_is_encryptable(&input->extra_attachments[i])) {
            return ERR_INVALID_ARG;
        }
        needed += att_fixed + input->extra_attachments[i].name_len;
    }
    if (out_cap < needed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    size_t pos = 0;
    uint8_t flags = 0;
    if (input->attachment != NULL) {
        flags |= E2EE_PAYLOAD_FLAG_ATT;
    }
    if (input->broadcast_to_channel) {
        flags |= E2EE_PAYLOAD_FLAG_BCAST;
    }
    out[pos++] = is_v3 ? E2EE_PAYLOAD_VERSION_V3 : E2EE_PAYLOAD_VERSION_V2;
    out[pos++] = (uint8_t)input->kind;
    out[pos++] = flags;
    clack_write_u64_le(out + pos, input->parent_id);
    pos += 8u;
    clack_write_u64_le(out + pos, input->target_message_id);
    pos += 8u;
    clack_write_u16_le(out + pos, (uint16_t)input->text.len);
    pos += 2u;
    if (input->text.len > 0) {
        memcpy(out + pos, input->text.ptr, input->text.len);
        pos += input->text.len;
    }
    if (is_v3) {
        out[pos++] = (uint8_t)(1u + input->extra_attachment_count);
    }
    if (input->attachment != NULL) {
        pos += e2ee_write_attachment_inner(out + pos, input->attachment);
    }
    for (uint8_t i = 0; i < input->extra_attachment_count; i++) {
        pos += e2ee_write_attachment_inner(out + pos, &input->extra_attachments[i]);
    }
    *out_len = pos;
    return ERR_OK;
}

ErrCode e2ee_dm_payload_encode(StrSlice text, const Attachment *encrypted_att_or_null,
                               uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out == NULL || out_len == NULL || (text.ptr == NULL && text.len > 0)) {
        return ERR_INVALID_ARG;
    }
    if (text.len > E2EE_MAX_TEXT_BYTES) {
        return ERR_INVALID_ARG;
    }
    if (text.len == 0 && encrypted_att_or_null == NULL) {
        return ERR_INVALID_ARG;
    }
    if (text.len > 0 && (!utf8_is_valid(text.ptr, text.len) || str_has_control_chars(text, true))) {
        return ERR_INVALID_UTF8;
    }
    if (encrypted_att_or_null != NULL) {
        if (!attachment_is_valid(encrypted_att_or_null) ||
            !encrypted_att_or_null->e2ee.is_encrypted ||
            encrypted_att_or_null->e2ee.cipher_size == 0 ||
            encrypted_att_or_null->e2ee.cipher_size > ATTACH_MAX_BYTES) {
            return ERR_INVALID_ARG;
        }
    }
    size_t needed = 4u + text.len;
    if (encrypted_att_or_null != NULL) {
        needed += (E2EE_ATTACHMENT_INNER_MAX - ATTACH_MAX_NAME_BYTES) +
                  encrypted_att_or_null->name_len;
    }
    if (out_cap < needed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    size_t pos = 0;
    out[pos++] = E2EE_PAYLOAD_VERSION;
    out[pos++] = (encrypted_att_or_null != NULL) ? E2EE_PAYLOAD_FLAG_ATT : 0u;
    clack_write_u16_le(out + pos, (uint16_t)text.len);
    pos += 2u;
    if (text.len > 0) {
        memcpy(out + pos, text.ptr, text.len);
        pos += text.len;
    }
    if (encrypted_att_or_null != NULL) {
        pos += e2ee_write_attachment_inner(out + pos, encrypted_att_or_null);
    }
    *out_len = pos;
    return ERR_OK;
}

static ErrCode e2ee_dm_payload_decode_v2(ByteSlice data, bool is_v3, E2eeDmPayload *out_payload) {
    if (data.len < 21u) {
        return ERR_MALFORMED_PACKET;
    }
    uint8_t kind_raw = data.ptr[1];
    uint8_t flags = data.ptr[2];
    if (!e2ee_msg_kind_is_valid(kind_raw) ||
        (flags & ~(E2EE_PAYLOAD_FLAG_ATT | E2EE_PAYLOAD_FLAG_BCAST)) != 0u) {
        return ERR_MALFORMED_PACKET;
    }
    E2eeMsgKind kind = (E2eeMsgKind)kind_raw;
    bool has_att = (flags & E2EE_PAYLOAD_FLAG_ATT) != 0u;
    bool broadcast = (flags & E2EE_PAYLOAD_FLAG_BCAST) != 0u;
    uint64_t parent_id = clack_read_u64_le(data.ptr + 3u);
    uint64_t target_id = clack_read_u64_le(data.ptr + 11u);
    uint16_t text_len = clack_read_u16_le(data.ptr + 19u);
    if (text_len > E2EE_MAX_TEXT_BYTES || (size_t)text_len > data.len - 21u) {
        return ERR_MALFORMED_PACKET;
    }
    size_t pos = 21u;
    StrSlice text = str_make((const char *)(data.ptr + pos), text_len);
    pos += text_len;
    if (text_len > 0 && (!utf8_is_valid(text.ptr, text.len) || str_has_control_chars(text, true))) {
        return ERR_INVALID_UTF8;
    }
    switch (kind) {
    case E2EE_MSG_POST:
        if (target_id != 0 || (broadcast && parent_id == 0) || (text_len == 0 && !has_att)) {
            return ERR_MALFORMED_PACKET;
        }
        break;
    case E2EE_MSG_EDIT:
        if (target_id == 0 || parent_id != 0 || broadcast || has_att || text_len == 0) {
            return ERR_MALFORMED_PACKET;
        }
        break;
    case E2EE_MSG_DELETE:
        if (target_id == 0 || parent_id != 0 || broadcast || has_att || text_len != 0) {
            return ERR_MALFORMED_PACKET;
        }
        break;
    }
    out_payload->kind = kind;
    out_payload->parent_id = parent_id;
    out_payload->broadcast_to_channel = broadcast;
    out_payload->target_message_id = target_id;
    out_payload->text = text;
    if (is_v3) {
        if (!has_att || pos >= data.len) {
            return ERR_MALFORMED_PACKET;
        }
        uint8_t count = data.ptr[pos++];
        if (count == 0 || count > ATTACH_MAX_PER_MESSAGE) {
            return ERR_MALFORMED_PACKET;
        }
        ErrCode err = e2ee_read_attachment_inner(data, &pos, &out_payload->attachment);
        if (err != ERR_OK) {
            return err;
        }
        for (uint8_t i = 1u; i < count; i++) {
            err = e2ee_read_attachment_inner(data, &pos, &out_payload->extra_attachments[i - 1u]);
            if (err != ERR_OK) {
                return err;
            }
        }
        out_payload->has_attachment = true;
        out_payload->attachment_count = count;
    } else if (has_att) {
        ErrCode err = e2ee_read_attachment_inner(data, &pos, &out_payload->attachment);
        if (err != ERR_OK) {
            return err;
        }
        out_payload->has_attachment = true;
        out_payload->attachment_count = 1u;
    }
    return (pos == data.len) ? ERR_OK : ERR_MALFORMED_PACKET;
}

ErrCode e2ee_dm_payload_decode(ByteSlice data, E2eeDmPayload *out_payload) {
    if (out_payload == NULL || (data.ptr == NULL && data.len > 0)) {
        return ERR_INVALID_ARG;
    }
    memset(out_payload, 0, sizeof(*out_payload));
    if (data.len < 4u) {
        return ERR_MALFORMED_PACKET;
    }
    if (data.ptr[0] == E2EE_PAYLOAD_VERSION_V2 || data.ptr[0] == E2EE_PAYLOAD_VERSION_V3) {
        return e2ee_dm_payload_decode_v2(data, data.ptr[0] == E2EE_PAYLOAD_VERSION_V3, out_payload);
    }
    if (data.ptr[0] != E2EE_PAYLOAD_VERSION) {
        return ERR_MALFORMED_PACKET;
    }
    uint8_t flags = data.ptr[1];
    if ((flags & ~E2EE_PAYLOAD_FLAG_ATT) != 0u) {
        return ERR_MALFORMED_PACKET;
    }
    bool has_att = (flags & E2EE_PAYLOAD_FLAG_ATT) != 0u;
    uint16_t text_len = clack_read_u16_le(data.ptr + 2u);
    if (text_len > E2EE_MAX_TEXT_BYTES || (size_t)text_len > data.len - 4u) {
        return ERR_MALFORMED_PACKET;
    }
    size_t pos = 4u;
    StrSlice text = str_make((const char *)(data.ptr + pos), text_len);
    pos += text_len;
    if (text_len == 0 && !has_att) {
        return ERR_MALFORMED_PACKET;
    }
    if (text_len > 0 && (!utf8_is_valid(text.ptr, text.len) || str_has_control_chars(text, true))) {
        return ERR_INVALID_UTF8;
    }
    out_payload->kind = E2EE_MSG_POST;
    out_payload->text = text;
    if (has_att) {
        ErrCode err = e2ee_read_attachment_inner(data, &pos, &out_payload->attachment);
        if (err != ERR_OK) {
            return err;
        }
        out_payload->has_attachment = true;
        out_payload->attachment_count = 1u;
    }
    if (pos != data.len) {
        return ERR_MALFORMED_PACKET;
    }
    return ERR_OK;
}

// ===========================================================================
// 1:1 DM Envelope (XChaCha20-Poly1305 + Ed25519 Authenticity)
// ===========================================================================

static void dm_sig_hash(const uint8_t aad[E2EE_AAD_BYTES], const uint8_t nonce[E2EE_NONCE_BYTES],
                        ByteSlice ciphertext, uint8_t out_digest[64]) {
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, 64u);
    crypto_generichash_update(&st, (const uint8_t *)"clack-dm-sig-v1", 15u);
    crypto_generichash_update(&st, aad, E2EE_AAD_BYTES);
    crypto_generichash_update(&st, nonce, E2EE_NONCE_BYTES);
    crypto_generichash_update(&st, ciphertext.ptr, ciphertext.len);
    crypto_generichash_final(&st, out_digest, 64u);
}

ErrCode e2ee_dm_seal(const E2eeIdentity *sender_keys, const uint8_t dm_key[E2EE_KEY_BYTES],
                     uint64_t channel_id, uint64_t sender_id, uint64_t sender_msg_id,
                     int64_t sender_ts_ms, ByteSlice plain_payload,
                     uint8_t *out, size_t out_cap, size_t *out_len) {
    if (sender_keys == NULL || dm_key == NULL || out == NULL || out_len == NULL ||
        plain_payload.ptr == NULL || plain_payload.len == 0 ||
        plain_payload.len > E2EE_MAX_INNER_PAYLOAD || channel_id == 0 || sender_id == 0 ||
        sender_msg_id == 0) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < plain_payload.len + E2EE_ENVELOPE_OVERHEAD) {
        return ERR_BUFFER_TOO_SMALL;
    }

    uint8_t aad[E2EE_AAD_BYTES];
    e2ee_aad_build(channel_id, sender_id, sender_msg_id, sender_ts_ms, aad);

    // 192-bit random nonce from OS CSPRNG: eliminates nonce-reuse risk.
    uint8_t nonce[E2EE_NONCE_BYTES];
    randombytes_buf(nonce, sizeof(nonce));

    uint8_t *ct_dst = out + E2EE_ENVELOPE_HEADER_BYTES;
    size_t ct_len = 0;
    ErrCode err = e2ee_aead_seal(dm_key, nonce, bytes_make(aad, sizeof(aad)), plain_payload,
                                 ct_dst, out_cap - E2EE_ENVELOPE_HEADER_BYTES, &ct_len);
    if (err != ERR_OK) {
        return err;
    }

    out[0] = E2EE_ENVELOPE_VERSION;
    out[1] = 0u;
    clack_write_u64_le(out + 2u, sender_msg_id);
    clack_write_u64_le(out + 10u, (uint64_t)sender_ts_ms);
    memcpy(out + 18u, nonce, E2EE_NONCE_BYTES);

    // Authenticate (AAD || nonce || ciphertext) with sender's Ed25519 identity key.
    uint8_t sig_digest[64];
    dm_sig_hash(aad, nonce, bytes_make(ct_dst, ct_len), sig_digest);
    crypto_sign_detached(out + 42u, NULL, sig_digest, sizeof(sig_digest), sender_keys->ed25519_sk);

    *out_len = E2EE_ENVELOPE_HEADER_BYTES + ct_len;
    return ERR_OK;
}

ErrCode e2ee_dm_open(const E2eePublicBundle *sender_bundle, const uint8_t dm_key[E2EE_KEY_BYTES],
                     uint64_t channel_id, uint64_t sender_id, ByteSlice envelope,
                     uint8_t *out_plain, size_t out_cap, size_t *out_len,
                     uint64_t *out_sender_msg_id, int64_t *out_sender_ts_ms) {
    if (sender_bundle == NULL || dm_key == NULL || out_plain == NULL || out_len == NULL ||
        envelope.ptr == NULL || channel_id == 0 || sender_id == 0) {
        return ERR_INVALID_ARG;
    }
    if (envelope.len <= E2EE_ENVELOPE_OVERHEAD || envelope.len > E2EE_MAX_ENVELOPE_BYTES) {
        return ERR_CRYPTO;
    }
    if (envelope.ptr[0] != E2EE_ENVELOPE_VERSION || envelope.ptr[1] != 0u) {
        return ERR_CRYPTO;
    }
    uint64_t sender_msg_id = clack_read_u64_le(envelope.ptr + 2u);
    int64_t sender_ts_ms = (int64_t)clack_read_u64_le(envelope.ptr + 10u);
    if (sender_msg_id == 0) {
        return ERR_CRYPTO;
    }
    const uint8_t *nonce = envelope.ptr + 18u;
    const uint8_t *sig = envelope.ptr + 42u;
    ByteSlice ciphertext = bytes_make(envelope.ptr + E2EE_ENVELOPE_HEADER_BYTES,
                                      envelope.len - E2EE_ENVELOPE_HEADER_BYTES);

    uint8_t aad[E2EE_AAD_BYTES];
    e2ee_aad_build(channel_id, sender_id, sender_msg_id, sender_ts_ms, aad);

    // 1. Verify Ed25519 sender signature BEFORE decrypting.
    uint8_t sig_digest[64];
    dm_sig_hash(aad, nonce, ciphertext, sig_digest);
    if (crypto_sign_verify_detached(sig, sig_digest, sizeof(sig_digest),
                                    sender_bundle->ed25519_pk) != 0) {
        return ERR_CRYPTO;
    }

    // 2. Decrypt and authenticate XChaCha20-Poly1305 AEAD bound to AAD.
    ErrCode err = e2ee_aead_open(dm_key, nonce, bytes_make(aad, sizeof(aad)), ciphertext,
                                 out_plain, out_cap, out_len);
    if (err != ERR_OK) {
        return err;
    }
    if (out_sender_msg_id != NULL) {
        *out_sender_msg_id = sender_msg_id;
    }
    if (out_sender_ts_ms != NULL) {
        *out_sender_ts_ms = sender_ts_ms;
    }
    return ERR_OK;
}

static void dm_sig_hash_v2(const uint8_t aad[E2EE_AAD_V2_BYTES],
                           const uint8_t nonce[E2EE_NONCE_BYTES], ByteSlice ciphertext,
                           uint8_t out_digest[64]) {
    crypto_generichash_state st;
    crypto_generichash_init(&st, NULL, 0, 64u);
    crypto_generichash_update(&st, (const uint8_t *)"clack-dm-sig-v2", 15u);
    crypto_generichash_update(&st, aad, E2EE_AAD_V2_BYTES);
    crypto_generichash_update(&st, nonce, E2EE_NONCE_BYTES);
    crypto_generichash_update(&st, ciphertext.ptr, ciphertext.len);
    crypto_generichash_final(&st, out_digest, 64u);
}

ErrCode e2ee_dm_seal_v2(const E2eeIdentity *sender_keys, const uint8_t dm_key[E2EE_KEY_BYTES],
                        uint64_t channel_id, uint64_t author_id, uint64_t sender_msg_id,
                        int64_t sender_ts_ms, E2eeMsgKind kind, uint64_t target_message_id,
                        ByteSlice plain_payload, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (sender_keys == NULL || dm_key == NULL || out == NULL || out_len == NULL ||
        plain_payload.ptr == NULL || plain_payload.len == 0 ||
        plain_payload.len > E2EE_MAX_INNER_PAYLOAD || channel_id == 0 || author_id == 0 ||
        sender_msg_id == 0 || !e2ee_msg_kind_is_valid((uint8_t)kind)) {
        return ERR_INVALID_ARG;
    }
    if ((kind == E2EE_MSG_POST && target_message_id != 0) ||
        (kind != E2EE_MSG_POST && target_message_id == 0)) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < plain_payload.len + E2EE_ENVELOPE_V2_OVERHEAD) {
        return ERR_BUFFER_TOO_SMALL;
    }

    uint8_t aad[E2EE_AAD_V2_BYTES];
    e2ee_aad_v2_build(channel_id, author_id, sender_msg_id, sender_ts_ms, kind, target_message_id,
                      aad);

    uint8_t nonce[E2EE_NONCE_BYTES];
    randombytes_buf(nonce, sizeof(nonce));

    uint8_t *ct_dst = out + E2EE_ENVELOPE_V2_HEADER_BYTES;
    size_t ct_len = 0;
    ErrCode err = e2ee_aead_seal(dm_key, nonce, bytes_make(aad, sizeof(aad)), plain_payload,
                                 ct_dst, out_cap - E2EE_ENVELOPE_V2_HEADER_BYTES, &ct_len);
    if (err != ERR_OK) {
        return err;
    }

    out[0] = E2EE_ENVELOPE_VERSION_V2;
    out[1] = (uint8_t)kind;
    clack_write_u64_le(out + 2u, sender_msg_id);
    clack_write_u64_le(out + 10u, (uint64_t)sender_ts_ms);
    clack_write_u64_le(out + 18u, target_message_id);
    memcpy(out + 26u, nonce, E2EE_NONCE_BYTES);

    uint8_t sig_digest[64];
    dm_sig_hash_v2(aad, nonce, bytes_make(ct_dst, ct_len), sig_digest);
    crypto_sign_detached(out + 50u, NULL, sig_digest, sizeof(sig_digest), sender_keys->ed25519_sk);

    *out_len = E2EE_ENVELOPE_V2_HEADER_BYTES + ct_len;
    return ERR_OK;
}

ErrCode e2ee_dm_open_v2(const E2eePublicBundle *sender_bundle, const uint8_t dm_key[E2EE_KEY_BYTES],
                        uint64_t channel_id, uint64_t author_id, E2eeMsgKind expected_kind,
                        uint64_t expected_target_id, ByteSlice envelope,
                        uint8_t *out_plain, size_t out_cap, size_t *out_len,
                        uint64_t *out_sender_msg_id, int64_t *out_sender_ts_ms) {
    if (sender_bundle == NULL || dm_key == NULL || out_plain == NULL || out_len == NULL ||
        envelope.ptr == NULL || channel_id == 0 || author_id == 0 ||
        !e2ee_msg_kind_is_valid((uint8_t)expected_kind)) {
        return ERR_INVALID_ARG;
    }
    if (envelope.len > 0 && envelope.ptr[0] == E2EE_ENVELOPE_VERSION) {
        if (expected_kind != E2EE_MSG_POST || expected_target_id != 0) {
            return ERR_CRYPTO;
        }
        return e2ee_dm_open(sender_bundle, dm_key, channel_id, author_id, envelope,
                            out_plain, out_cap, out_len, out_sender_msg_id, out_sender_ts_ms);
    }
    if (envelope.len <= E2EE_ENVELOPE_V2_OVERHEAD || envelope.len > E2EE_MAX_ENVELOPE_BYTES) {
        return ERR_CRYPTO;
    }
    if (envelope.ptr[0] != E2EE_ENVELOPE_VERSION_V2 ||
        envelope.ptr[1] != (uint8_t)expected_kind) {
        return ERR_CRYPTO;
    }
    uint64_t sender_msg_id = clack_read_u64_le(envelope.ptr + 2u);
    int64_t sender_ts_ms = (int64_t)clack_read_u64_le(envelope.ptr + 10u);
    uint64_t target_id = clack_read_u64_le(envelope.ptr + 18u);
    if (sender_msg_id == 0 || target_id != expected_target_id) {
        return ERR_CRYPTO;
    }
    const uint8_t *nonce = envelope.ptr + 26u;
    const uint8_t *sig = envelope.ptr + 50u;
    ByteSlice ciphertext = bytes_make(envelope.ptr + E2EE_ENVELOPE_V2_HEADER_BYTES,
                                      envelope.len - E2EE_ENVELOPE_V2_HEADER_BYTES);

    uint8_t aad[E2EE_AAD_V2_BYTES];
    e2ee_aad_v2_build(channel_id, author_id, sender_msg_id, sender_ts_ms, expected_kind,
                      expected_target_id, aad);

    uint8_t sig_digest[64];
    dm_sig_hash_v2(aad, nonce, ciphertext, sig_digest);
    if (crypto_sign_verify_detached(sig, sig_digest, sizeof(sig_digest),
                                    sender_bundle->ed25519_pk) != 0) {
        return ERR_CRYPTO;
    }

    ErrCode err = e2ee_aead_open(dm_key, nonce, bytes_make(aad, sizeof(aad)), ciphertext,
                                 out_plain, out_cap, out_len);
    if (err != ERR_OK) {
        return err;
    }
    if (out_sender_msg_id != NULL) {
        *out_sender_msg_id = sender_msg_id;
    }
    if (out_sender_ts_ms != NULL) {
        *out_sender_ts_ms = sender_ts_ms;
    }
    return ERR_OK;
}

bool e2ee_replay_check(E2eeReplayWindow *win, uint64_t sender_msg_id) {
    if (win == NULL || sender_msg_id == 0) {
        return false;
    }
    for (uint32_t i = 0; i < win->count; i++) {
        if (win->seen[i] == sender_msg_id) {
            return false;
        }
    }
    win->seen[win->cursor] = sender_msg_id;
    win->cursor = (win->cursor + 1u) % E2EE_REPLAY_WINDOW_SIZE;
    if (win->count < E2EE_REPLAY_WINDOW_SIZE) {
        win->count++;
    }
    return true;
}

// ===========================================================================
// Client-Side Encrypted File Attachments (Streaming XChaCha20-Poly1305)
// ===========================================================================

size_t e2ee_file_encrypted_size(size_t plain_len) {
    if (plain_len == 0 || plain_len > ATTACH_MAX_BYTES) {
        return 0;
    }
    size_t chunks = (plain_len + E2EE_FILE_CHUNK_BYTES - 1u) / E2EE_FILE_CHUNK_BYTES;
    size_t overhead = chunks * E2EE_FILE_CHUNK_ABYTES;
    if (plain_len > SIZE_MAX - overhead) {
        return 0;
    }
    return plain_len + overhead;
}

ErrCode e2ee_file_encrypt(ByteSlice plain, uint8_t out_key[E2EE_KEY_BYTES],
                          uint8_t out_header[E2EE_FILE_HEADER_BYTES],
                          uint8_t *out, size_t out_cap, size_t *out_len) {
    if (plain.ptr == NULL || plain.len == 0 || out_key == NULL || out_header == NULL ||
        out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t expected = e2ee_file_encrypted_size(plain.len);
    if (expected == 0 || expected > ATTACH_MAX_BYTES) {
        return ERR_TOO_LARGE;
    }
    if (out_cap < expected) {
        return ERR_BUFFER_TOO_SMALL;
    }

    crypto_secretstream_xchacha20poly1305_keygen(out_key);
    crypto_secretstream_xchacha20poly1305_state st;
    if (crypto_secretstream_xchacha20poly1305_init_push(&st, out_header, out_key) != 0) {
        sodium_memzero(out_key, E2EE_KEY_BYTES);
        return ERR_CRYPTO;
    }

    size_t in_pos = 0;
    size_t out_pos = 0;
    while (in_pos < plain.len) {
        size_t rem = plain.len - in_pos;
        size_t chunk = (rem > E2EE_FILE_CHUNK_BYTES) ? E2EE_FILE_CHUNK_BYTES : rem;
        unsigned char tag = (in_pos + chunk == plain.len)
                                ? crypto_secretstream_xchacha20poly1305_TAG_FINAL
                                : crypto_secretstream_xchacha20poly1305_TAG_MESSAGE;
        unsigned long long written = 0;
        int rc = crypto_secretstream_xchacha20poly1305_push(
            &st, out + out_pos, &written, plain.ptr + in_pos, (unsigned long long)chunk,
            NULL, 0, tag);
        if (rc != 0) {
            sodium_memzero(&st, sizeof(st));
            sodium_memzero(out_key, E2EE_KEY_BYTES);
            return ERR_CRYPTO;
        }
        in_pos += chunk;
        out_pos += (size_t)written;
    }
    sodium_memzero(&st, sizeof(st));
    *out_len = out_pos;
    return ERR_OK;
}

ErrCode e2ee_file_decrypt(ByteSlice cipher, const uint8_t key[E2EE_KEY_BYTES],
                          const uint8_t header[E2EE_FILE_HEADER_BYTES],
                          uint8_t *out, size_t out_cap, size_t *out_len) {
    if (cipher.ptr == NULL || cipher.len <= E2EE_FILE_CHUNK_ABYTES || key == NULL ||
        header == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    crypto_secretstream_xchacha20poly1305_state st;
    if (crypto_secretstream_xchacha20poly1305_init_pull(&st, header, key) != 0) {
        return ERR_CRYPTO;
    }

    size_t in_pos = 0;
    size_t out_pos = 0;
    bool saw_final = false;
    while (in_pos < cipher.len) {
        size_t rem = cipher.len - in_pos;
        size_t max_chunk_wire = E2EE_FILE_CHUNK_BYTES + E2EE_FILE_CHUNK_ABYTES;
        size_t chunk_wire = (rem > max_chunk_wire) ? max_chunk_wire : rem;
        if (chunk_wire <= E2EE_FILE_CHUNK_ABYTES) {
            sodium_memzero(&st, sizeof(st));
            return ERR_CRYPTO;
        }
        size_t chunk_plain = chunk_wire - E2EE_FILE_CHUNK_ABYTES;
        if (out_pos + chunk_plain > out_cap) {
            sodium_memzero(&st, sizeof(st));
            return ERR_BUFFER_TOO_SMALL;
        }
        unsigned long long written = 0;
        unsigned char tag = 0;
        int rc = crypto_secretstream_xchacha20poly1305_pull(
            &st, out + out_pos, &written, &tag, cipher.ptr + in_pos,
            (unsigned long long)chunk_wire, NULL, 0);
        if (rc != 0) {
            sodium_memzero(&st, sizeof(st));
            return ERR_CRYPTO;
        }
        in_pos += chunk_wire;
        out_pos += (size_t)written;
        if (tag == crypto_secretstream_xchacha20poly1305_TAG_FINAL) {
            saw_final = true;
            break;
        }
    }
    sodium_memzero(&st, sizeof(st));
    // Reject truncated streams or trailing unauthenticated bytes after TAG_FINAL.
    if (!saw_final || in_pos != cipher.len) {
        return ERR_CRYPTO;
    }
    *out_len = out_pos;
    return ERR_OK;
}

// ===========================================================================
// Encrypted Personal Sync (Part 14B: Later bookmarks & Reminders)
// ===========================================================================

#define E2EE_PERSONAL_VERSION  1u
#define E2EE_PERSONAL_AAD_BYTES (22u + 8u + 8u)

static const uint8_t E2EE_PERSONAL_KEY_DOMAIN[] = "clack-personal-sync-v1";
static const uint8_t E2EE_PERSONAL_AAD_DOMAIN[] = "clack-bookmark-sync-v1";

static ErrCode e2ee_personal_derive_key(const E2eeIdentity *self_id, uint64_t user_id,
                                        uint8_t out_key[E2EE_KEY_BYTES]) {
    if (self_id == NULL || user_id == 0) {
        return ERR_INVALID_ARG;
    }
    uint8_t input[sizeof(E2EE_PERSONAL_KEY_DOMAIN) - 1u + 8u];
    memcpy(input, E2EE_PERSONAL_KEY_DOMAIN, sizeof(E2EE_PERSONAL_KEY_DOMAIN) - 1u);
    clack_write_u64_le(input + sizeof(E2EE_PERSONAL_KEY_DOMAIN) - 1u, user_id);
    int rc = crypto_generichash_blake2b(out_key, E2EE_KEY_BYTES, input, sizeof(input),
                                         self_id->x25519_sk, E2EE_X25519_SK_BYTES);
    sodium_memzero(input, sizeof(input));
    return (rc == 0) ? ERR_OK : ERR_CRYPTO;
}

static void e2ee_personal_aad(uint64_t user_id, uint64_t sync_version,
                              uint8_t out_aad[E2EE_PERSONAL_AAD_BYTES]) {
    memcpy(out_aad, E2EE_PERSONAL_AAD_DOMAIN, 22u);
    clack_write_u64_le(out_aad + 22u, user_id);
    clack_write_u64_le(out_aad + 30u, sync_version);
}

ErrCode e2ee_personal_seal(const E2eeIdentity *self_id, uint64_t user_id, uint64_t sync_version,
                           ByteSlice plain, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (self_id == NULL || user_id == 0 || sync_version == 0 || plain.ptr == NULL || plain.len == 0 ||
        out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (plain.len > SIZE_MAX - E2EE_PERSONAL_OVERHEAD) {
        return ERR_TOO_LARGE;
    }
    size_t needed = plain.len + E2EE_PERSONAL_OVERHEAD;
    if (out_cap < needed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t key[E2EE_KEY_BYTES];
    ErrCode err = e2ee_personal_derive_key(self_id, user_id, key);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t nonce[E2EE_NONCE_BYTES];
    randombytes_buf(nonce, sizeof(nonce));
    uint8_t aad[E2EE_PERSONAL_AAD_BYTES];
    e2ee_personal_aad(user_id, sync_version, aad);

    out[0] = E2EE_PERSONAL_VERSION;
    memcpy(out + 1u, nonce, E2EE_NONCE_BYTES);
    size_t ct_len = 0;
    err = e2ee_aead_seal(key, nonce, bytes_make(aad, sizeof(aad)), plain,
                         out + 1u + E2EE_NONCE_BYTES, out_cap - 1u - E2EE_NONCE_BYTES, &ct_len);
    sodium_memzero(key, sizeof(key));
    if (err == ERR_OK) {
        *out_len = 1u + E2EE_NONCE_BYTES + ct_len;
    }
    return err;
}

ErrCode e2ee_personal_open(const E2eeIdentity *self_id, uint64_t user_id, uint64_t sync_version,
                           ByteSlice sealed, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (self_id == NULL || user_id == 0 || sync_version == 0 || sealed.ptr == NULL ||
        out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (sealed.len <= E2EE_PERSONAL_OVERHEAD || sealed.ptr[0] != E2EE_PERSONAL_VERSION) {
        return ERR_CRYPTO;
    }
    uint8_t key[E2EE_KEY_BYTES];
    ErrCode err = e2ee_personal_derive_key(self_id, user_id, key);
    if (err != ERR_OK) {
        return err;
    }
    const uint8_t *nonce = sealed.ptr + 1u;
    ByteSlice ct = bytes_make(sealed.ptr + 1u + E2EE_NONCE_BYTES,
                              sealed.len - 1u - E2EE_NONCE_BYTES);
    uint8_t aad[E2EE_PERSONAL_AAD_BYTES];
    e2ee_personal_aad(user_id, sync_version, aad);
    err = e2ee_aead_open(key, nonce, bytes_make(aad, sizeof(aad)), ct, out, out_cap, out_len);
    sodium_memzero(key, sizeof(key));
    return err;
}
