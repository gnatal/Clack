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
#define MEDIA_FLAG_VIDEO    0x01u
#define MEDIA_FLAG_CONTROL  0x02u
#define MEDIA_FLAG_SCREEN   0x04u  // Part 19: screen-share video track.
#define MEDIA_FLAG_ANNOTATE 0x08u  // Part 19: ephemeral screen annotation vector.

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

// ===========================================================================
// Part 19: Group Media Keys (SFU-style E2EE Group Huddles)
// ===========================================================================
// Each participant generates a random per-epoch XChaCha20-Poly1305 sender key
// and distributes it pairwise (authenticated X25519 crypto_box_easy) to every
// current huddle member. Keys rotate immediately on participant join or leave
// so departed peers cannot decrypt subsequent media and new joiners cannot
// decrypt prior media. The hub SFU only sees the unencrypted header and
// forwards encrypted datagrams verbatim without ever holding media keys.

#define GROUP_MEDIA_MAGIC            0xC7u
#define GROUP_MEDIA_HEADER_BYTES     30u  // magic(1)+flags(1)+huddle_id(8)+sender_id(8)+epoch(4)+seq(8)
#define GROUP_MEDIA_OVERHEAD         (GROUP_MEDIA_HEADER_BYTES + MEDIA_CRYPTO_TAG_BYTES)
#define GROUP_MEDIA_MAX_PAYLOAD      (MEDIA_CRYPTO_MAX_DATAGRAM - GROUP_MEDIA_OVERHEAD)
#define GROUP_MEDIA_MAX_PEERS        16u
#define GROUP_MEDIA_SEALED_KEY_BYTES 92u  // nonce(24) + plain(52) + mac(16)

typedef struct GroupMediaCrypto GroupMediaCrypto;

// Allocates a fresh ephemeral X25519 keypair + initial sender key (epoch 1)
// in guarded libsodium memory.
ErrCode group_media_crypto_create(uint64_t huddle_id, uint64_t self_user_id,
                                  GroupMediaCrypto **out_gmc);
void group_media_crypto_destroy(GroupMediaCrypto **gmc);

void group_media_crypto_public_key(const GroupMediaCrypto *gmc,
                                   uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]);
uint32_t group_media_crypto_epoch(const GroupMediaCrypto *gmc);

// Generates a fresh random sender key, bumps tx_epoch, and resets tx_seq.
// Must be called whenever a participant joins or leaves the huddle.
ErrCode group_media_crypto_rotate(GroupMediaCrypto *gmc);

// Seals our current (tx_epoch, tx_key) for one peer using authenticated X25519.
ErrCode group_media_crypto_seal_key(const GroupMediaCrypto *gmc,
                                    const uint8_t peer_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                                    uint8_t out_sealed[GROUP_MEDIA_SEALED_KEY_BYTES]);

// Opens and installs a peer's sender media key for `sender_id`. Rejects
// stale/downgraded epochs (< currently installed epoch for that peer).
ErrCode group_media_crypto_install_peer_key(GroupMediaCrypto *gmc, uint64_t sender_id,
                                            const uint8_t sender_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                                            const uint8_t sealed[GROUP_MEDIA_SEALED_KEY_BYTES]);

// Immediately wipes and removes a departed peer's receive key and replay state.
void group_media_crypto_remove_peer(GroupMediaCrypto *gmc, uint64_t sender_id);

// Encrypts one group media datagram under our current sender key + epoch.
ErrCode group_media_crypto_seal(GroupMediaCrypto *gmc, uint8_t flags, ByteSlice plain,
                                uint8_t *out, size_t out_cap, size_t *out_len);

// Authenticates, checks the per-peer replay window, and decrypts one group
// media datagram. Outputs sender_id, flags, epoch, and seq.
ErrCode group_media_crypto_open(GroupMediaCrypto *gmc, ByteSlice datagram,
                                uint64_t *out_sender_id, uint8_t *out_flags,
                                uint32_t *out_epoch, uint64_t *out_seq,
                                uint8_t *out, size_t out_cap, size_t *out_len);

#endif
