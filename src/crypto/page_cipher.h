#ifndef CLACK_CRYPTO_PAGE_CIPHER_H
#define CLACK_CRYPTO_PAGE_CIPHER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define PAGE_CIPHER_KEY_BYTES     32u
#define PAGE_CIPHER_RESERVE_BYTES 40u

typedef struct {
    uint8_t key[PAGE_CIPHER_KEY_BYTES];
} PageCipherKey;

ErrCode page_cipher_derive(const uint8_t master[PAGE_CIPHER_KEY_BYTES], PageCipherKey *out_key);
void page_cipher_wipe(PageCipherKey *key);

bool page_cipher_seal(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page, size_t page_len);
bool page_cipher_open(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page, size_t page_len);

#endif
