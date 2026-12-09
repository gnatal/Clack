#include "crypto/page_cipher.h"

#include <sodium.h>
#include <string.h>

_Static_assert(PAGE_CIPHER_RESERVE_BYTES ==
                   crypto_aead_xchacha20poly1305_ietf_NPUBBYTES + crypto_aead_xchacha20poly1305_ietf_ABYTES,
               "reserve holds nonce + tag");

static const uint8_t PAGE_KEY_DOMAIN[] = "clack-db-page-v1";

ErrCode page_cipher_derive(const uint8_t master[PAGE_CIPHER_KEY_BYTES], PageCipherKey *out_key) {
    if (master == NULL || out_key == NULL) {
        return ERR_INVALID_ARG;
    }
    crypto_generichash(out_key->key, PAGE_CIPHER_KEY_BYTES, PAGE_KEY_DOMAIN, sizeof(PAGE_KEY_DOMAIN) - 1u,
                       master, PAGE_CIPHER_KEY_BYTES);
    return ERR_OK;
}

void page_cipher_wipe(PageCipherKey *key) {
    if (key != NULL) {
        sodium_memzero(key, sizeof(*key));
    }
}

bool page_cipher_seal(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page, size_t page_len) {
    const PageCipherKey *key = ctx;
    if (key == NULL || page == NULL || aad == NULL || page_len <= PAGE_CIPHER_RESERVE_BYTES) {
        return false;
    }
    size_t body = page_len - PAGE_CIPHER_RESERVE_BYTES;
    uint8_t *nonce = page + body;
    uint8_t *tag = nonce + crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
    randombytes_buf(nonce, crypto_aead_xchacha20poly1305_ietf_NPUBBYTES);
    // In-place encryption is supported by libsodium when c == m exactly.
    return crypto_aead_xchacha20poly1305_ietf_encrypt_detached(page, tag, NULL, page, body, aad, aad_len, NULL,
                                                               nonce, key->key) == 0;
}

bool page_cipher_open(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page, size_t page_len) {
    const PageCipherKey *key = ctx;
    if (key == NULL || page == NULL || aad == NULL || page_len <= PAGE_CIPHER_RESERVE_BYTES) {
        return false;
    }
    size_t body = page_len - PAGE_CIPHER_RESERVE_BYTES;
    const uint8_t *nonce = page + body;
    const uint8_t *tag = nonce + crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
    if (crypto_aead_xchacha20poly1305_ietf_decrypt_detached(page, NULL, page, body, tag, aad, aad_len, nonce,
                                                            key->key) != 0) {
        return false;
    }
    // SQLite never uses reserved bytes, and its WAL checksums cover them as
    // zeros: hand back exactly what it wrote.
    sodium_memzero(page + body, PAGE_CIPHER_RESERVE_BYTES);
    return true;
}
