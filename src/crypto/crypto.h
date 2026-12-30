#ifndef CLACK_CRYPTO_CRYPTO_H
#define CLACK_CRYPTO_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define CRYPTO_PUBLIC_KEY_BYTES    32u
#define CRYPTO_STREAM_HEADER_BYTES 24u
#define CRYPTO_STREAM_ABYTES       17u
#define CRYPTO_SAFETY_CODE_CHARS   30u

typedef enum {
    CRYPTO_ROLE_CLIENT,
    CRYPTO_ROLE_SERVER,
} CryptoRole;

typedef struct CryptoSession CryptoSession;

ErrCode crypto_init(void);

ErrCode crypto_session_create(CryptoRole role, CryptoSession **out_session);
void crypto_session_destroy(CryptoSession **session);

void crypto_session_public_key(const CryptoSession *session,
                               uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]);

ErrCode crypto_session_derive(CryptoSession *session,
                              const uint8_t peer_key[CRYPTO_PUBLIC_KEY_BYTES],
                              uint8_t out_header[CRYPTO_STREAM_HEADER_BYTES]);

ErrCode crypto_session_accept_header(CryptoSession *session,
                                     const uint8_t header[CRYPTO_STREAM_HEADER_BYTES]);

ErrCode crypto_session_encrypt(CryptoSession *session, ByteSlice plain,
                               uint8_t *out, size_t out_cap, size_t *out_len);
ErrCode crypto_session_decrypt(CryptoSession *session, ByteSlice cipher,
                               uint8_t *out, size_t out_cap, size_t *out_len);

#define CRYPTO_TOKEN_BYTES      32u
#define CRYPTO_TOKEN_HASH_BYTES 32u

void crypto_random_bytes(uint8_t *out, size_t len);
void crypto_token_hash(const uint8_t token[CRYPTO_TOKEN_BYTES],
                       uint8_t out_hash[CRYPTO_TOKEN_HASH_BYTES]);
bool crypto_bytes_equal(const uint8_t *a, const uint8_t *b, size_t len);
void crypto_wipe(void *ptr, size_t len);
ErrCode crypto_base64url_encode(ByteSlice data, char *out, size_t cap);
ErrCode crypto_base64_encode(ByteSlice data, char *out, size_t cap);
ErrCode crypto_base64_decode(StrSlice text, uint8_t *out, size_t cap, size_t *out_len);

#define CRYPTO_SHA256_BYTES 32u

void crypto_sha256(ByteSlice data, uint8_t out[CRYPTO_SHA256_BYTES]);

typedef struct CryptoSha256 CryptoSha256;
ErrCode crypto_sha256_create(CryptoSha256 **out_state);
void crypto_sha256_update(CryptoSha256 *state, ByteSlice data);
void crypto_sha256_final(CryptoSha256 *state, uint8_t out[CRYPTO_SHA256_BYTES]);
void crypto_sha256_destroy(CryptoSha256 **state);

void crypto_session_safety_code(const CryptoSession *session,
                                char out[CRYPTO_SAFETY_CODE_CHARS]);

#endif
