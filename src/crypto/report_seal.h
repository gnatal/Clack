#ifndef CLACK_CRYPTO_REPORT_SEAL_H
#define CLACK_CRYPTO_REPORT_SEAL_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Part 21: the decrypted copy of a reported message, readable only by the
// workspace admins (the hub stores it but cannot open it).
//
// A random 32-byte content key encrypts the plaintext with
// XChaCha20-Poly1305 (associated data binds the channel and message ids, so
// a sealed copy cannot be passed off as a report on another message). The
// key is sealed (crypto_box_seal) to each admin's published X25519 identity
// key. Layout:
//
//   u8 version (1) | u8 n | n x (u64 BE user_id | 80-byte sealed key)
//   | 24-byte nonce | ciphertext (plaintext + 16-byte tag)

#define REPORT_SEAL_VERSION        1u
#define REPORT_SEAL_MAX_RECIPIENTS 16u
#define REPORT_SEAL_MAX_PLAIN      12000u
#define REPORT_SEAL_X25519_BYTES   32u

typedef struct {
    uint64_t user_id;
    uint8_t x25519_pk[REPORT_SEAL_X25519_BYTES];
} ReportRecipient;

// Bytes report_seal writes for n recipients and plain_len bytes.
size_t report_sealed_size(size_t recipient_count, size_t plain_len);
ErrCode report_seal(const ReportRecipient *recipients, size_t count, uint64_t channel_id, uint64_t message_id,
                    ByteSlice plain, uint8_t *out, size_t cap, size_t *out_len);
// ERR_NOT_FOUND when the copy was not sealed to my_id; ERR_CRYPTO when it
// does not open (tampered, or for another message).
ErrCode report_open(uint64_t my_id, const uint8_t x25519_pk[REPORT_SEAL_X25519_BYTES],
                    const uint8_t x25519_sk[REPORT_SEAL_X25519_BYTES], uint64_t channel_id, uint64_t message_id,
                    ByteSlice sealed, uint8_t *out, size_t cap, size_t *out_len);

#endif
