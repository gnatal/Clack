#ifndef CLACK_CRYPTO_PAGE_CIPHER_H
#define CLACK_CRYPTO_PAGE_CIPHER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Page-level authenticated encryption for the client's local SQLite file
// (Part 10: the decrypted-message search index must never sit on disk in
// plaintext). XChaCha20-Poly1305 (libsodium), a fresh 192-bit random nonce on
// every write, and the page's file and offset bound as associated data so
// pages cannot be swapped or replayed into another position undetected.
//
// Page layout (len bytes, SQLite's reserved tail holds our metadata):
//   [0, len - 40)        ciphertext (same length as the plaintext it replaces)
//   [len - 40, len - 16) nonce
//   [len - 16, len)      Poly1305 tag
//
// The function signatures match db/db.h's DbCipher callbacks, so the db/
// module never depends on crypto/ (CLAUDE.md §2); app.c wires them together.

#define PAGE_CIPHER_KEY_BYTES     32u
#define PAGE_CIPHER_RESERVE_BYTES 40u

typedef struct {
    uint8_t key[PAGE_CIPHER_KEY_BYTES];  // SECRET.
} PageCipherKey;

// Derives the page key from a 32-byte master secret (kept in the OS keychain).
ErrCode page_cipher_derive(const uint8_t master[PAGE_CIPHER_KEY_BYTES], PageCipherKey *out_key);
void page_cipher_wipe(PageCipherKey *key);

// `ctx` is a PageCipherKey. Both work in place and return false on failure
// (wrong key, tampering, or a page too small to hold the reserve).
bool page_cipher_seal(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page, size_t page_len);
bool page_cipher_open(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page, size_t page_len);

#endif
