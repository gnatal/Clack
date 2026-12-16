#include "crypto/report_seal.h"

#include <sodium.h>
#include <string.h>

#define REPORT_KEY_BYTES    crypto_aead_xchacha20poly1305_ietf_KEYBYTES
#define REPORT_NONCE_BYTES  crypto_aead_xchacha20poly1305_ietf_NPUBBYTES
#define REPORT_TAG_BYTES    crypto_aead_xchacha20poly1305_ietf_ABYTES
#define REPORT_SEALED_KEY   (crypto_box_SEALBYTES + REPORT_KEY_BYTES)
#define REPORT_ENTRY_BYTES  (8u + REPORT_SEALED_KEY)
#define REPORT_AD_BYTES     (sizeof(REPORT_AD_DOMAIN) - 1u + 16u)

static const char REPORT_AD_DOMAIN[] = "clack-report-v1";

static void report_put_u64(uint8_t *out, uint64_t v) {
    for (size_t i = 0; i < 8u; i++) {
        out[i] = (uint8_t)(v >> (56u - 8u * i));
    }
}

static uint64_t report_get_u64(const uint8_t *in) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8u; i++) {
        v = (v << 8u) | in[i];
    }
    return v;
}

static void report_ad(uint64_t channel_id, uint64_t message_id, uint8_t out[REPORT_AD_BYTES]) {
    memcpy(out, REPORT_AD_DOMAIN, sizeof(REPORT_AD_DOMAIN) - 1u);
    report_put_u64(out + sizeof(REPORT_AD_DOMAIN) - 1u, channel_id);
    report_put_u64(out + sizeof(REPORT_AD_DOMAIN) - 1u + 8u, message_id);
}

size_t report_sealed_size(size_t recipient_count, size_t plain_len) {
    return 2u + recipient_count * REPORT_ENTRY_BYTES + REPORT_NONCE_BYTES + plain_len + REPORT_TAG_BYTES;
}

ErrCode report_seal(const ReportRecipient *recipients, size_t count, uint64_t channel_id, uint64_t message_id,
                    ByteSlice plain, uint8_t *out, size_t cap, size_t *out_len) {
    if (recipients == NULL || count == 0 || count > REPORT_SEAL_MAX_RECIPIENTS || out == NULL || out_len == NULL ||
        (plain.len > 0 && plain.ptr == NULL) || plain.len > REPORT_SEAL_MAX_PLAIN) {
        return ERR_INVALID_ARG;
    }
    size_t total = report_sealed_size(count, plain.len);
    if (total > cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t key[REPORT_KEY_BYTES];
    crypto_aead_xchacha20poly1305_ietf_keygen(key);
    out[0] = (uint8_t)REPORT_SEAL_VERSION;
    out[1] = (uint8_t)count;
    size_t at = 2u;
    ErrCode err = ERR_OK;
    for (size_t i = 0; i < count && err == ERR_OK; i++) {
        report_put_u64(out + at, recipients[i].user_id);
        if (crypto_box_seal(out + at + 8u, key, sizeof(key), recipients[i].x25519_pk) != 0) {
            err = ERR_CRYPTO;
        }
        at += REPORT_ENTRY_BYTES;
    }
    uint8_t ad[REPORT_AD_BYTES];
    report_ad(channel_id, message_id, ad);
    if (err == ERR_OK) {
        randombytes_buf(out + at, REPORT_NONCE_BYTES);
        unsigned long long ct_len = 0;
        if (crypto_aead_xchacha20poly1305_ietf_encrypt(out + at + REPORT_NONCE_BYTES, &ct_len, plain.ptr, plain.len,
                                                       ad, sizeof(ad), NULL, out + at, key) != 0) {
            err = ERR_CRYPTO;
        }
    }
    sodium_memzero(key, sizeof(key));
    if (err == ERR_OK) {
        *out_len = total;
    }
    return err;
}

ErrCode report_open(uint64_t my_id, const uint8_t x25519_pk[REPORT_SEAL_X25519_BYTES],
                    const uint8_t x25519_sk[REPORT_SEAL_X25519_BYTES], uint64_t channel_id, uint64_t message_id,
                    ByteSlice sealed, uint8_t *out, size_t cap, size_t *out_len) {
    if (x25519_pk == NULL || x25519_sk == NULL || out == NULL || out_len == NULL || sealed.ptr == NULL ||
        sealed.len < 2u) {
        return ERR_INVALID_ARG;
    }
    size_t count = sealed.ptr[1];
    if (sealed.ptr[0] != REPORT_SEAL_VERSION || count == 0 || count > REPORT_SEAL_MAX_RECIPIENTS ||
        sealed.len < report_sealed_size(count, 0)) {
        return ERR_MALFORMED_PACKET;
    }
    size_t body = 2u + count * REPORT_ENTRY_BYTES;
    size_t ct_len = sealed.len - body - REPORT_NONCE_BYTES;
    if (ct_len - REPORT_TAG_BYTES > cap) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t key[REPORT_KEY_BYTES];
    bool has_key = false;
    for (size_t i = 0; i < count && !has_key; i++) {
        const uint8_t *entry = sealed.ptr + 2u + i * REPORT_ENTRY_BYTES;
        has_key = report_get_u64(entry) == my_id &&
                  crypto_box_seal_open(key, entry + 8u, REPORT_SEALED_KEY, x25519_pk, x25519_sk) == 0;
    }
    if (!has_key) {
        return ERR_NOT_FOUND;
    }
    uint8_t ad[REPORT_AD_BYTES];
    report_ad(channel_id, message_id, ad);
    unsigned long long n = 0;
    int rc = crypto_aead_xchacha20poly1305_ietf_decrypt(out, &n, NULL, sealed.ptr + body + REPORT_NONCE_BYTES, ct_len,
                                                        ad, sizeof(ad), sealed.ptr + body, key);
    sodium_memzero(key, sizeof(key));
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    *out_len = (size_t)n;
    return ERR_OK;
}
