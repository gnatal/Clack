#ifndef CLACK_CRYPTO_MEDIA_CRYPTO_H
#define CLACK_CRYPTO_MEDIA_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/crypto.h"

#define MEDIA_CRYPTO_MAGIC        0xC6u
#define MEDIA_CRYPTO_HEADER_BYTES 18u
#define MEDIA_CRYPTO_TAG_BYTES    16u
#define MEDIA_CRYPTO_OVERHEAD     (MEDIA_CRYPTO_HEADER_BYTES + MEDIA_CRYPTO_TAG_BYTES)
#define MEDIA_CRYPTO_MAX_DATAGRAM 1400u
#define MEDIA_CRYPTO_MAX_PAYLOAD  (MEDIA_CRYPTO_MAX_DATAGRAM - MEDIA_CRYPTO_OVERHEAD)

#define MEDIA_FLAG_VIDEO    0x01u
#define MEDIA_FLAG_CONTROL  0x02u
#define MEDIA_FLAG_SCREEN   0x04u
#define MEDIA_FLAG_ANNOTATE 0x08u

typedef struct MediaCrypto MediaCrypto;

ErrCode media_crypto_create(CryptoRole role, MediaCrypto **out_mc);
void media_crypto_destroy(MediaCrypto **mc);

void media_crypto_public_key(const MediaCrypto *mc, uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]);

ErrCode media_crypto_derive(MediaCrypto *mc, uint64_t call_id,
                            const uint8_t peer_key[CRYPTO_PUBLIC_KEY_BYTES]);

ErrCode media_crypto_seal(MediaCrypto *mc, uint8_t flags, ByteSlice plain,
                          uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode media_crypto_open(MediaCrypto *mc, ByteSlice datagram, uint8_t *out_flags,
                          uint64_t *out_seq, uint8_t *out, size_t out_cap, size_t *out_len);

void media_crypto_safety_code(const MediaCrypto *mc, char out[CRYPTO_SAFETY_CODE_CHARS]);

#define GROUP_MEDIA_MAGIC            0xC7u
#define GROUP_MEDIA_HEADER_BYTES     30u
#define GROUP_MEDIA_OVERHEAD         (GROUP_MEDIA_HEADER_BYTES + MEDIA_CRYPTO_TAG_BYTES)
#define GROUP_MEDIA_MAX_PAYLOAD      (MEDIA_CRYPTO_MAX_DATAGRAM - GROUP_MEDIA_OVERHEAD)
#define GROUP_MEDIA_MAX_PEERS        16u
#define GROUP_MEDIA_SEALED_KEY_BYTES 92u

typedef struct GroupMediaCrypto GroupMediaCrypto;

ErrCode group_media_crypto_create(uint64_t huddle_id, uint64_t self_user_id,
                                  GroupMediaCrypto **out_gmc);
void group_media_crypto_destroy(GroupMediaCrypto **gmc);

void group_media_crypto_public_key(const GroupMediaCrypto *gmc,
                                   uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]);
uint32_t group_media_crypto_epoch(const GroupMediaCrypto *gmc);

ErrCode group_media_crypto_bind(GroupMediaCrypto *gmc, uint64_t huddle_id);

ErrCode group_media_crypto_rotate(GroupMediaCrypto *gmc);

ErrCode group_media_crypto_seal_key(const GroupMediaCrypto *gmc,
                                    const uint8_t peer_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                                    uint8_t out_sealed[GROUP_MEDIA_SEALED_KEY_BYTES]);

ErrCode group_media_crypto_install_peer_key(GroupMediaCrypto *gmc, uint64_t sender_id,
                                            const uint8_t sender_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                                            const uint8_t sealed[GROUP_MEDIA_SEALED_KEY_BYTES]);

void group_media_crypto_remove_peer(GroupMediaCrypto *gmc, uint64_t sender_id);

ErrCode group_media_crypto_seal(GroupMediaCrypto *gmc, uint8_t flags, ByteSlice plain,
                                uint8_t *out, size_t out_cap, size_t *out_len);

ErrCode group_media_crypto_open(GroupMediaCrypto *gmc, ByteSlice datagram,
                                uint64_t *out_sender_id, uint8_t *out_flags,
                                uint32_t *out_epoch, uint64_t *out_seq,
                                uint8_t *out, size_t out_cap, size_t *out_len);

#endif
