#ifndef CLACK_CRYPTO_CRYPTO_H
#define CLACK_CRYPTO_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Thin wrapper over libsodium. No primitives are implemented here: the
// session combines crypto_kx (X25519 key exchange -> per-direction keys) with
// crypto_secretstream_xchacha20poly1305 (authenticated, ordered stream that
// rejects tampering, reordering, replay and truncation of messages).
//
// Keys are ephemeral (fresh per connection), which gives forward secrecy but
// NOT authentication: an active man-in-the-middle is only detected if both
// users compare the safety code out of band (see documentation/protocol_v1.md).

#define CRYPTO_PUBLIC_KEY_BYTES    32u
#define CRYPTO_STREAM_HEADER_BYTES 24u
#define CRYPTO_STREAM_ABYTES       17u
// "1234 5678 ..." : 6 groups of 4 digits + spaces + NUL.
#define CRYPTO_SAFETY_CODE_CHARS   30u

typedef enum {
    CRYPTO_ROLE_CLIENT,  // The peer that dialled out.
    CRYPTO_ROLE_SERVER,  // The peer that accepted the connection.
} CryptoRole;

typedef struct CryptoSession CryptoSession;

// Must be called once (from any thread) before any other crypto function.
ErrCode crypto_init(void);

ErrCode crypto_session_create(CryptoRole role, CryptoSession **out_session);
void crypto_session_destroy(CryptoSession **session);  // Wipes keys.

void crypto_session_public_key(const CryptoSession *session,
                               uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]);

// Step 1: derive directional keys from the peer's public key and produce the
// header that must be sent to the peer to start our outbound stream.
ErrCode crypto_session_derive(CryptoSession *session,
                              const uint8_t peer_key[CRYPTO_PUBLIC_KEY_BYTES],
                              uint8_t out_header[CRYPTO_STREAM_HEADER_BYTES]);

// Step 2: initialise our inbound stream from the header the peer sent.
ErrCode crypto_session_accept_header(CryptoSession *session,
                                     const uint8_t header[CRYPTO_STREAM_HEADER_BYTES]);

// out_cap must be >= plain.len + CRYPTO_STREAM_ABYTES.
ErrCode crypto_session_encrypt(CryptoSession *session, ByteSlice plain,
                               uint8_t *out, size_t out_cap, size_t *out_len);
// Returns ERR_CRYPTO if the ciphertext was forged, altered or replayed.
ErrCode crypto_session_decrypt(CryptoSession *session, ByteSlice cipher,
                               uint8_t *out, size_t out_cap, size_t *out_len);

// --- Session tokens (Part 2 hub authentication) ---------------------------
// Tokens are 256-bit values from the OS CSPRNG. The server stores only their
// BLAKE2b hash, so a leaked server database does not reveal usable tokens.
// A fast hash is appropriate here (unlike passwords) because the input is
// uniformly random and cannot be brute-forced.

#define CRYPTO_TOKEN_BYTES      32u
#define CRYPTO_TOKEN_HASH_BYTES 32u

void crypto_random_bytes(uint8_t *out, size_t len);
void crypto_token_hash(const uint8_t token[CRYPTO_TOKEN_BYTES],
                       uint8_t out_hash[CRYPTO_TOKEN_HASH_BYTES]);
// Constant-time comparison (no early exit that would leak timing).
bool crypto_bytes_equal(const uint8_t *a, const uint8_t *b, size_t len);
// Zeroes memory in a way the compiler may not optimise away.
void crypto_wipe(void *ptr, size_t len);

// --- SHA-256 (Part 3: content addressing of attachments) ------------------
// Blobs are named by their SHA-256 digest on the hub and in the client cache,
// so a file's identity never depends on a name chosen by the sender.

#define CRYPTO_SHA256_BYTES 32u

void crypto_sha256(ByteSlice data, uint8_t out[CRYPTO_SHA256_BYTES]);

// Incremental hashing for data that arrives in chunks.
typedef struct CryptoSha256 CryptoSha256;
ErrCode crypto_sha256_create(CryptoSha256 **out_state);
void crypto_sha256_update(CryptoSha256 *state, ByteSlice data);
// Writes the digest; the state must not be updated afterwards.
void crypto_sha256_final(CryptoSha256 *state, uint8_t out[CRYPTO_SHA256_BYTES]);
void crypto_sha256_destroy(CryptoSha256 **state);

// Human-comparable code derived from both public keys. Identical on both
// ends of an un-tampered connection. Valid after crypto_session_derive.
void crypto_session_safety_code(const CryptoSession *session,
                                char out[CRYPTO_SAFETY_CODE_CHARS]);

#endif
