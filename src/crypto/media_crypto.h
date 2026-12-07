#ifndef CLACK_CRYPTO_MEDIA_CRYPTO_H
#define CLACK_CRYPTO_MEDIA_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/crypto.h"

// End-to-end encrypted UDP datagram transport for real-time voice & video
// calls (Part 6). Uses libsodium exclusively:
//   * Ephemeral X25519 key exchange (crypto_kx) -> directional tx/rx keys.
//   * AEAD XChaCha20-Poly1305 per datagram with the 18-byte packet header
//     bound as Additional Authenticated Data (AAD).
//   * 64-packet sliding-window replay protection (SRTP-style).
//
// Even when packets traverse the hub's UDP relay ("Relay Only" privacy mode),
// the hub only sees an outer routing token and cannot decrypt or tamper with
// audio or video frames.

#define MEDIA_CRYPTO_MAGIC        0xC6u
#define MEDIA_CRYPTO_HEADER_BYTES 18u  // magic(1) + flags(1) + call_id(8) + seq(8)
#define MEDIA_CRYPTO_TAG_BYTES    16u  // Poly1305 authentication tag.
#define MEDIA_CRYPTO_OVERHEAD     (MEDIA_CRYPTO_HEADER_BYTES + MEDIA_CRYPTO_TAG_BYTES)
#define MEDIA_CRYPTO_MAX_DATAGRAM 1400u
#define MEDIA_CRYPTO_MAX_PAYLOAD  (MEDIA_CRYPTO_MAX_DATAGRAM - MEDIA_CRYPTO_OVERHEAD)

// Flags carried in the authenticated datagram header.
#define MEDIA_FLAG_VIDEO   0x01u
#define MEDIA_FLAG_CONTROL 0x02u

typedef struct MediaCrypto MediaCrypto;

// Allocates a fresh ephemeral X25519 keypair in guarded libsodium memory.
// Caller uses CRYPTO_ROLE_CLIENT; callee uses CRYPTO_ROLE_SERVER.
ErrCode media_crypto_create(CryptoRole role, MediaCrypto **out_mc);
void media_crypto_destroy(MediaCrypto **mc);

void media_crypto_public_key(const MediaCrypto *mc, uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]);

// Derives directional AEAD keys from the peer's X25519 public key and binds
// the session to `call_id` (must be non-zero). Wipes the X25519 secret key.
ErrCode media_crypto_derive(MediaCrypto *mc, uint64_t call_id,
                            const uint8_t peer_key[CRYPTO_PUBLIC_KEY_BYTES]);

// Encrypts one datagram with the next monotonic sequence number.
// out_cap must be >= plain.len + MEDIA_CRYPTO_OVERHEAD.
ErrCode media_crypto_seal(MediaCrypto *mc, uint8_t flags, ByteSlice plain,
                          uint8_t *out, size_t out_cap, size_t *out_len);

// Authenticates, checks the replay window, and decrypts one UDP datagram.
// Returns ERR_CRYPTO on wrong call_id, forged tag, or replayed/stale seq.
ErrCode media_crypto_open(MediaCrypto *mc, ByteSlice datagram, uint8_t *out_flags,
                          uint64_t *out_seq, uint8_t *out, size_t out_cap, size_t *out_len);

// Human-comparable call safety code derived from both media keys.
void media_crypto_safety_code(const MediaCrypto *mc, char out[CRYPTO_SAFETY_CODE_CHARS]);

#endif
