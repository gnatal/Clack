#ifndef CLACK_CRYPTO_TOTP_H
#define CLACK_CRYPTO_TOTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Time-based one-time passwords (RFC 6238 over RFC 4226 HOTP), the variant
// every authenticator app understands: HMAC-SHA1, 30 second steps, 6 digits.
//
// HMAC-SHA1 comes from OpenSSL (libsodium has no SHA-1). A build without
// OpenSSL reports ERR_UNAVAILABLE from totp_code, and the hub then does not
// offer 2FA (PROTO_FEATURE_TOTP is clear). Nothing here is home-grown
// cryptography: only the RFC's truncation and the base32 text encoding.

#define TOTP_SECRET_BYTES   20u  // 160 bits, as RFC 4226 recommends.
#define TOTP_STEP_SECONDS   30u
#define TOTP_DIGITS         6u
#define TOTP_MODULUS        1000000u
// Steps accepted on either side of now (clock drift between phone and hub).
#define TOTP_WINDOW_STEPS   1u
// Unpadded base32 of a 20-byte secret: 32 characters.
#define TOTP_BASE32_CHARS   32u
// otpauth://totp/<issuer>:<name>?secret=...&issuer=... (both percent-encoded).
#define TOTP_MAX_URI_BYTES  512u

// True when this build can compute codes (OpenSSL present).
bool totp_is_available(void);
// The HOTP value for `counter`, reduced to `digits` (6..8) decimal digits.
ErrCode totp_hotp(const uint8_t *secret, size_t secret_len, uint64_t counter, uint32_t digits,
                  uint32_t *out_code);
// The 6-digit code for a 30 second step.
ErrCode totp_code(const uint8_t secret[TOTP_SECRET_BYTES], uint64_t step, uint32_t *out_code);
// The step a Unix time (seconds) falls into.
uint64_t totp_step_at(int64_t unix_seconds);
// Accepts `code` for any step in [now - window, now + window] that is strictly
// later than `last_used_step` (so a code can never be replayed). On success
// *out_step is the matching step, to be stored as the new last_used_step.
ErrCode totp_verify(const uint8_t secret[TOTP_SECRET_BYTES], uint32_t code, int64_t unix_seconds,
                    uint64_t last_used_step, uint64_t *out_step);

// RFC 4648 base32 without padding (A-Z, 2-7). `out` gets
// ceil(len * 8 / 5) characters plus a NUL; returns ERR_BUFFER_TOO_SMALL otherwise.
ErrCode totp_base32_encode(const uint8_t *data, size_t len, char *out, size_t out_cap);
// The authenticator provisioning URI (Key Uri Format). `issuer` and
// `account` are percent-encoded; both must be non-empty valid UTF-8.
ErrCode totp_provisioning_uri(const uint8_t secret[TOTP_SECRET_BYTES], StrSlice issuer, StrSlice account,
                              char *out, size_t out_cap);
// Parses user input: digits only after removing spaces; 6 digits exactly.
bool totp_parse_code(StrSlice typed, uint32_t *out_code);

#endif
