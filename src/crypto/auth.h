#ifndef CLACK_CRYPTO_AUTH_H
#define CLACK_CRYPTO_AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"

#define AUTH_PASSWORD_HASH_CHARS 128u

typedef enum {
    AUTH_COST_INTERACTIVE,
    AUTH_COST_MIN,
} AuthCost;

ErrCode auth_password_hash(StrSlice password, AuthCost cost, char out_hash[AUTH_PASSWORD_HASH_CHARS]);
ErrCode auth_password_verify(const char *hash, StrSlice password);

#define AUTH_TOKEN_VERSION     1u
#define AUTH_TOKEN_BYTES       73u
#define AUTH_TOKEN_KEY_BYTES   32u
#define AUTH_TOKEN_SECRET_BYTES 16u
#define AUTH_SECRET_HASH_BYTES 32u

typedef struct {
    uint64_t session_id;
    uint64_t user_id;
    uint64_t expires_ms;
    uint8_t secret[AUTH_TOKEN_SECRET_BYTES];
} AuthTokenClaims;

void auth_token_key_generate(uint8_t out_key[AUTH_TOKEN_KEY_BYTES]);
void auth_token_sign(const uint8_t key[AUTH_TOKEN_KEY_BYTES], const AuthTokenClaims *claims,
                     uint8_t out_token[AUTH_TOKEN_BYTES]);
ErrCode auth_token_verify(const uint8_t key[AUTH_TOKEN_KEY_BYTES], const uint8_t token[AUTH_TOKEN_BYTES],
                          uint64_t now_ms, AuthTokenClaims *out_claims);
void auth_secret_hash(const uint8_t secret[AUTH_TOKEN_SECRET_BYTES], uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);

void auth_reset_code_generate(char out_code[RESET_CODE_CHARS + 1]);
void auth_reset_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);

void auth_invite_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);

#define AUTH_IDENTITY_PUBLIC_BYTES 32u
#define AUTH_IDENTITY_SECRET_BYTES 64u
#define AUTH_SIGNATURE_BYTES       64u
#define AUTH_FINGERPRINT_CHARS     40u

void auth_identity_generate(uint8_t out_public[AUTH_IDENTITY_PUBLIC_BYTES],
                            uint8_t out_secret[AUTH_IDENTITY_SECRET_BYTES]);
void auth_hello_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t kx_key[32],
                     uint8_t out_signature[AUTH_SIGNATURE_BYTES]);
bool auth_hello_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t kx_key[32],
                       const uint8_t signature[AUTH_SIGNATURE_BYTES]);
void auth_fed_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t *signed_bytes, size_t len,
                   uint8_t out_signature[AUTH_SIGNATURE_BYTES]);
bool auth_fed_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t *signed_bytes, size_t len,
                     const uint8_t signature[AUTH_SIGNATURE_BYTES]);
void auth_policy_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t *signed_bytes, size_t len,
                      uint8_t out_signature[AUTH_SIGNATURE_BYTES]);
bool auth_policy_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t *signed_bytes, size_t len,
                        const uint8_t signature[AUTH_SIGNATURE_BYTES]);
void auth_identity_fingerprint(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES],
                               char out[AUTH_FINGERPRINT_CHARS]);

#endif
