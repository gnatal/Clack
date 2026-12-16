#ifndef CLACK_CRYPTO_AUTH_H
#define CLACK_CRYPTO_AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"

// Accounts (Part 5): password hashing, signed session tokens and the hub's
// long-term identity key. Thin wrappers over libsodium; nothing is invented
// here. See documentation/auth_and_profiles.md for the whole lifecycle.

// --- Passwords: Argon2id -------------------------------------------------

// Encoded hash string ("$argon2id$v=19$m=...") including its NUL.
#define AUTH_PASSWORD_HASH_CHARS 128u

typedef enum {
    AUTH_COST_INTERACTIVE,  // libsodium's interactive limits (64 MiB, 2 passes).
    AUTH_COST_MIN,          // The smallest allowed cost: tests only.
} AuthCost;

// Hashes with a fresh random salt; the salt and the cost travel in the
// string, so verification needs nothing else.
ErrCode auth_password_hash(StrSlice password, AuthCost cost, char out_hash[AUTH_PASSWORD_HASH_CHARS]);
// ERR_OK on a match, ERR_AUTH_FAILED otherwise (also for a malformed hash).
ErrCode auth_password_verify(const char *hash, StrSlice password);

// --- Session tokens --------------------------------------------------------
//
//   version(1) | session_id(8) | user_id(8) | expires_ms(8) | secret(16) | mac(32)
//
// The mac (HMAC-SHA-512/256 under a key only the hub knows) makes the token
// tamper-evident: changing the expiry or the user id breaks it, and it can be
// checked before any database lookup. The secret's hash is stored with the
// session row, so a leaked database yields no usable tokens and deleting the
// row (sign-out) revokes the token even though its mac is still valid.

#define AUTH_TOKEN_VERSION     1u
#define AUTH_TOKEN_BYTES       73u
#define AUTH_TOKEN_KEY_BYTES   32u
#define AUTH_TOKEN_SECRET_BYTES 16u
#define AUTH_SECRET_HASH_BYTES 32u

typedef struct {
    uint64_t session_id;
    uint64_t user_id;
    uint64_t expires_ms;  // Unix time in milliseconds.
    uint8_t secret[AUTH_TOKEN_SECRET_BYTES];
} AuthTokenClaims;

void auth_token_key_generate(uint8_t out_key[AUTH_TOKEN_KEY_BYTES]);
void auth_token_sign(const uint8_t key[AUTH_TOKEN_KEY_BYTES], const AuthTokenClaims *claims,
                     uint8_t out_token[AUTH_TOKEN_BYTES]);
// ERR_AUTH_FAILED: unknown version or bad mac (tampered, or not ours).
// ERR_SESSION_EXPIRED: authentic but now_ms >= expires_ms.
ErrCode auth_token_verify(const uint8_t key[AUTH_TOKEN_KEY_BYTES], const uint8_t token[AUTH_TOKEN_BYTES],
                          uint64_t now_ms, AuthTokenClaims *out_claims);
void auth_secret_hash(const uint8_t secret[AUTH_TOKEN_SECRET_BYTES], uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);

// --- Password reset codes ----------------------------------------------------
//
// One-time codes (core/profile.h: RESET_CODE_*) the hub's operator issues.
// The hub stores only their hash, like session secrets.

// A fresh code in canonical form, NUL-terminated.
void auth_reset_code_generate(char out_code[RESET_CODE_CHARS + 1]);
// BLAKE2b-256 of the canonical code. A fast hash is enough: the code carries
// 100 random bits, and the hub locks the account after repeated misses.
void auth_reset_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);

// --- Workspace invite codes (Part 13) ---------------------------------------
//
// Same alphabet and length as reset codes (generate them with
// auth_reset_code_generate); hashed under a separate context so the two kinds
// of code can never be confused. The hub stores only this hash.
void auth_invite_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);

// --- Hub identity: Ed25519 ---------------------------------------------------
//
// The hub signs its ephemeral key-exchange key with a long-term identity key.
// Clients pin that key on first use, so a later man-in-the-middle (who cannot
// sign) is detected before any password or token is sent.

#define AUTH_IDENTITY_PUBLIC_BYTES 32u
#define AUTH_IDENTITY_SECRET_BYTES 64u
#define AUTH_SIGNATURE_BYTES       64u
// "ab12 cd34 ..." : 8 groups of 4 hex digits, spaces, NUL.
#define AUTH_FINGERPRINT_CHARS     40u

void auth_identity_generate(uint8_t out_public[AUTH_IDENTITY_PUBLIC_BYTES],
                            uint8_t out_secret[AUTH_IDENTITY_SECRET_BYTES]);
// Signs the domain-separated hello ("clack-hello-v5" || kx_key).
void auth_hello_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t kx_key[32],
                     uint8_t out_signature[AUTH_SIGNATURE_BYTES]);
bool auth_hello_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t kx_key[32],
                       const uint8_t signature[AUTH_SIGNATURE_BYTES]);
// Part 16: hub-to-hub federation envelopes. The hub identity signs
// BLAKE2b-256("clack-fed-v1" || envelope bytes before the signature), so a
// hello signature can never be replayed as an envelope and vice versa.
void auth_fed_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t *signed_bytes, size_t len,
                   uint8_t out_signature[AUTH_SIGNATURE_BYTES]);
bool auth_fed_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t *signed_bytes, size_t len,
                     const uint8_t signature[AUTH_SIGNATURE_BYTES]);
// Part 21: the workspace compliance policy (net/protocol.h,
// proto_policy_signed_bytes), under its own signature domain.
void auth_policy_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t *signed_bytes, size_t len,
                      uint8_t out_signature[AUTH_SIGNATURE_BYTES]);
bool auth_policy_verify(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES], const uint8_t *signed_bytes, size_t len,
                        const uint8_t signature[AUTH_SIGNATURE_BYTES]);
// Short human-comparable form of an identity key (first 16 bytes of its
// BLAKE2b hash, in hex groups).
void auth_identity_fingerprint(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES],
                               char out[AUTH_FINGERPRINT_CHARS]);

#endif
