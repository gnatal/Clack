#ifndef CLACK_CRYPTO_TOTP_H
#define CLACK_CRYPTO_TOTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define TOTP_SECRET_BYTES   20u
#define TOTP_STEP_SECONDS   30u
#define TOTP_DIGITS         6u
#define TOTP_MODULUS        1000000u
#define TOTP_WINDOW_STEPS   1u
#define TOTP_BASE32_CHARS   32u
#define TOTP_MAX_URI_BYTES  512u

bool totp_is_available(void);
ErrCode totp_hotp(const uint8_t *secret, size_t secret_len, uint64_t counter, uint32_t digits,
                  uint32_t *out_code);
ErrCode totp_code(const uint8_t secret[TOTP_SECRET_BYTES], uint64_t step, uint32_t *out_code);
uint64_t totp_step_at(int64_t unix_seconds);
ErrCode totp_verify(const uint8_t secret[TOTP_SECRET_BYTES], uint32_t code, int64_t unix_seconds,
                    uint64_t last_used_step, uint64_t *out_step);

ErrCode totp_base32_encode(const uint8_t *data, size_t len, char *out, size_t out_cap);
ErrCode totp_provisioning_uri(const uint8_t secret[TOTP_SECRET_BYTES], StrSlice issuer, StrSlice account,
                              char *out, size_t out_cap);
bool totp_parse_code(StrSlice typed, uint32_t *out_code);

#endif
