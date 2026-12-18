#ifndef CLACK_CRYPTO_REPORT_SEAL_H
#define CLACK_CRYPTO_REPORT_SEAL_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define REPORT_SEAL_VERSION        1u
#define REPORT_SEAL_MAX_RECIPIENTS 16u
#define REPORT_SEAL_MAX_PLAIN      12000u
#define REPORT_SEAL_X25519_BYTES   32u

typedef struct {
    uint64_t user_id;
    uint8_t x25519_pk[REPORT_SEAL_X25519_BYTES];
} ReportRecipient;

size_t report_sealed_size(size_t recipient_count, size_t plain_len);
ErrCode report_seal(const ReportRecipient *recipients, size_t count, uint64_t channel_id, uint64_t message_id,
                    ByteSlice plain, uint8_t *out, size_t cap, size_t *out_len);
ErrCode report_open(uint64_t my_id, const uint8_t x25519_pk[REPORT_SEAL_X25519_BYTES],
                    const uint8_t x25519_sk[REPORT_SEAL_X25519_BYTES], uint64_t channel_id, uint64_t message_id,
                    ByteSlice sealed, uint8_t *out, size_t cap, size_t *out_len);

#endif
