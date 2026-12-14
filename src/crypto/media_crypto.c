#include "crypto/media_crypto.h"

#include <sodium.h>
#include <stdio.h>
#include <string.h>

_Static_assert(MEDIA_CRYPTO_TAG_BYTES == crypto_aead_xchacha20poly1305_ietf_ABYTES,
               "AEAD tag size mismatch");
_Static_assert(crypto_aead_xchacha20poly1305_ietf_KEYBYTES == crypto_kx_SESSIONKEYBYTES,
               "AEAD key size mismatch");
_Static_assert(crypto_aead_xchacha20poly1305_ietf_NPUBBYTES == 24u, "AEAD nonce size");

#define REPLAY_WINDOW_BITS 64u

struct MediaCrypto {
    CryptoRole role;
    bool has_derived;
    uint64_t call_id;
    uint8_t public_key[crypto_kx_PUBLICKEYBYTES];
    uint8_t secret_key[crypto_kx_SECRETKEYBYTES];
    uint8_t peer_key[crypto_kx_PUBLICKEYBYTES];
    uint8_t rx_key[crypto_kx_SESSIONKEYBYTES];
    uint8_t tx_key[crypto_kx_SESSIONKEYBYTES];
    uint64_t tx_seq;
    // Replay protection: bit 0 corresponds to rx_highest_seq, bit k to
    // rx_highest_seq - k (for 0 <= k < 64).
    bool rx_has_packet;
    uint64_t rx_highest_seq;
    uint64_t rx_window;
};

static void be_put_u64(uint8_t *out, uint64_t value) {
    for (size_t i = 0; i < 8; i++) {
        out[i] = (uint8_t)(value >> (56u - 8u * i));
    }
}

static uint64_t be_get_u64(const uint8_t *in) {
    uint64_t value = 0;
    for (size_t i = 0; i < 8; i++) {
        value = (value << 8) | in[i];
    }
    return value;
}

static void media_build_nonce(uint64_t call_id, uint64_t seq, uint64_t dir_tag,
                              uint8_t out[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES]) {
    be_put_u64(&out[0], call_id);
    be_put_u64(&out[8], seq);
    be_put_u64(&out[16], dir_tag);
}

static uint64_t media_tx_dir_tag(CryptoRole role) {
    return (role == CRYPTO_ROLE_CLIENT) ? 0x434C4B4D4331ULL : 0x434C4B4D5332ULL;
}

static uint64_t media_rx_dir_tag(CryptoRole role) {
    return (role == CRYPTO_ROLE_CLIENT) ? 0x434C4B4D5332ULL : 0x434C4B4D4331ULL;
}

ErrCode media_crypto_create(CryptoRole role, MediaCrypto **out_mc) {
    if (out_mc == NULL) {
        return ERR_INVALID_ARG;
    }
    MediaCrypto *mc = sodium_malloc(sizeof(*mc));
    if (mc == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memset(mc, 0, sizeof(*mc));
    mc->role = role;
    crypto_kx_keypair(mc->public_key, mc->secret_key);
    *out_mc = mc;
    return ERR_OK;
}

void media_crypto_destroy(MediaCrypto **mc) {
    if (mc == NULL || *mc == NULL) {
        return;
    }
    sodium_free(*mc);  // Zeroes keys before freeing.
    *mc = NULL;
}

void media_crypto_public_key(const MediaCrypto *mc, uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]) {
    if (mc != NULL && out_key != NULL) {
        memcpy(out_key, mc->public_key, CRYPTO_PUBLIC_KEY_BYTES);
    }
}

ErrCode media_crypto_derive(MediaCrypto *mc, uint64_t call_id,
                            const uint8_t peer_key[CRYPTO_PUBLIC_KEY_BYTES]) {
    if (mc == NULL || call_id == 0 || peer_key == NULL || mc->has_derived) {
        return ERR_INVALID_ARG;
    }
    memcpy(mc->peer_key, peer_key, CRYPTO_PUBLIC_KEY_BYTES);
    int rc = 0;
    switch (mc->role) {
    case CRYPTO_ROLE_CLIENT:
        rc = crypto_kx_client_session_keys(mc->rx_key, mc->tx_key, mc->public_key,
                                           mc->secret_key, mc->peer_key);
        break;
    case CRYPTO_ROLE_SERVER:
        rc = crypto_kx_server_session_keys(mc->rx_key, mc->tx_key, mc->public_key,
                                           mc->secret_key, mc->peer_key);
        break;
    }
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    sodium_memzero(mc->secret_key, sizeof(mc->secret_key));
    mc->call_id = call_id;
    mc->has_derived = true;
    return ERR_OK;
}

ErrCode media_crypto_seal(MediaCrypto *mc, uint8_t flags, ByteSlice plain,
                          uint8_t *out, size_t out_cap, size_t *out_len) {
    if (mc == NULL || out == NULL || out_len == NULL || !mc->has_derived) {
        return ERR_INVALID_ARG;
    }
    if (plain.len > MEDIA_CRYPTO_MAX_PAYLOAD) {
        return ERR_FRAME_TOO_LARGE;
    }
    if (out_cap < plain.len + MEDIA_CRYPTO_OVERHEAD) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (mc->tx_seq == UINT64_MAX) {
        return ERR_CRYPTO;  // Never wrap a nonce.
    }
    mc->tx_seq++;
    uint64_t seq = mc->tx_seq;

    out[0] = MEDIA_CRYPTO_MAGIC;
    out[1] = flags;
    be_put_u64(&out[2], mc->call_id);
    be_put_u64(&out[10], seq);

    uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES];
    media_build_nonce(mc->call_id, seq, media_tx_dir_tag(mc->role), nonce);

    static const uint8_t EMPTY[1] = {0};
    const uint8_t *src = (plain.ptr != NULL) ? plain.ptr : EMPTY;
    unsigned long long cipher_len = 0;
    int rc = crypto_aead_xchacha20poly1305_ietf_encrypt(
        &out[MEDIA_CRYPTO_HEADER_BYTES], &cipher_len, src, (unsigned long long)plain.len,
        out, MEDIA_CRYPTO_HEADER_BYTES, NULL, nonce, mc->tx_key);
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    *out_len = MEDIA_CRYPTO_HEADER_BYTES + (size_t)cipher_len;
    return ERR_OK;
}

static bool replay_is_allowed(const MediaCrypto *mc, uint64_t seq) {
    if (seq == 0) {
        return false;
    }
    if (!mc->rx_has_packet || seq > mc->rx_highest_seq) {
        return true;
    }
    uint64_t delta = mc->rx_highest_seq - seq;
    if (delta >= REPLAY_WINDOW_BITS) {
        return false;
    }
    return (mc->rx_window & (1ULL << delta)) == 0;
}

static void replay_record(MediaCrypto *mc, uint64_t seq) {
    if (!mc->rx_has_packet) {
        mc->rx_has_packet = true;
        mc->rx_highest_seq = seq;
        mc->rx_window = 1ULL;
        return;
    }
    if (seq > mc->rx_highest_seq) {
        uint64_t shift = seq - mc->rx_highest_seq;
        if (shift >= REPLAY_WINDOW_BITS) {
            mc->rx_window = 1ULL;
        } else {
            mc->rx_window = (mc->rx_window << shift) | 1ULL;
        }
        mc->rx_highest_seq = seq;
    } else {
        uint64_t delta = mc->rx_highest_seq - seq;
        if (delta < REPLAY_WINDOW_BITS) {
            mc->rx_window |= (1ULL << delta);
        }
    }
}

ErrCode media_crypto_open(MediaCrypto *mc, ByteSlice datagram, uint8_t *out_flags,
                          uint64_t *out_seq, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (mc == NULL || out == NULL || out_len == NULL || !mc->has_derived) {
        return ERR_INVALID_ARG;
    }
    if (datagram.ptr == NULL || datagram.len < MEDIA_CRYPTO_OVERHEAD ||
        datagram.len > MEDIA_CRYPTO_MAX_DATAGRAM) {
        return ERR_CRYPTO;
    }
    if (datagram.ptr[0] != MEDIA_CRYPTO_MAGIC) {
        return ERR_CRYPTO;
    }
    uint8_t flags = datagram.ptr[1];
    uint64_t call_id = be_get_u64(&datagram.ptr[2]);
    uint64_t seq = be_get_u64(&datagram.ptr[10]);
    if (call_id != mc->call_id || !replay_is_allowed(mc, seq)) {
        return ERR_CRYPTO;
    }
    size_t cipher_len = datagram.len - MEDIA_CRYPTO_HEADER_BYTES;
    size_t expected_plain = cipher_len - MEDIA_CRYPTO_TAG_BYTES;
    if (out_cap < expected_plain) {
        return ERR_BUFFER_TOO_SMALL;
    }

    uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES];
    media_build_nonce(call_id, seq, media_rx_dir_tag(mc->role), nonce);

    unsigned long long plain_len = 0;
    int rc = crypto_aead_xchacha20poly1305_ietf_decrypt(
        out, &plain_len, NULL, &datagram.ptr[MEDIA_CRYPTO_HEADER_BYTES],
        (unsigned long long)cipher_len, datagram.ptr, MEDIA_CRYPTO_HEADER_BYTES,
        nonce, mc->rx_key);
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    // Only advance the replay window AFTER authentication succeeds.
    replay_record(mc, seq);
    if (out_flags != NULL) {
        *out_flags = flags;
    }
    if (out_seq != NULL) {
        *out_seq = seq;
    }
    *out_len = (size_t)plain_len;
    return ERR_OK;
}

void media_crypto_safety_code(const MediaCrypto *mc, char out[CRYPTO_SAFETY_CODE_CHARS]) {
    if (mc == NULL || out == NULL || !mc->has_derived) {
        if (out != NULL) {
            out[0] = '\0';
        }
        return;
    }
    const uint8_t *client_key = (mc->role == CRYPTO_ROLE_CLIENT) ? mc->public_key : mc->peer_key;
    const uint8_t *server_key = (mc->role == CRYPTO_ROLE_CLIENT) ? mc->peer_key : mc->public_key;
    uint8_t digest[12] = {0};
    crypto_generichash_state state;
    crypto_generichash_init(&state, NULL, 0, sizeof(digest));
    crypto_generichash_update(&state, (const uint8_t *)"clack-call-safety-v1", 20);
    crypto_generichash_update(&state, client_key, CRYPTO_PUBLIC_KEY_BYTES);
    crypto_generichash_update(&state, server_key, CRYPTO_PUBLIC_KEY_BYTES);
    crypto_generichash_final(&state, digest, sizeof(digest));

    size_t pos = 0;
    for (size_t group = 0; group < 6; group++) {
        unsigned value = ((unsigned)digest[group * 2] << 8) | digest[group * 2 + 1];
        const char *separator = (group == 0) ? "" : " ";
        int n = snprintf(&out[pos], CRYPTO_SAFETY_CODE_CHARS - pos, "%s%04u", separator, value % 10000u);
        if (n < 0) {
            break;
        }
        pos += (size_t)n;
    }
}

// ===========================================================================
// Part 19: Group Media Keys (SFU-style E2EE Group Huddles)
// ===========================================================================

#define GROUP_KEY_PLAIN_BYTES (8u + 8u + 4u + crypto_aead_xchacha20poly1305_ietf_KEYBYTES)

_Static_assert(GROUP_MEDIA_SEALED_KEY_BYTES ==
                   crypto_box_NONCEBYTES + GROUP_KEY_PLAIN_BYTES + crypto_box_MACBYTES,
               "Group sealed key size mismatch");

typedef struct {
    bool is_used;
    uint64_t user_id;
    uint32_t epoch;
    uint8_t rx_key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES];
    bool rx_has_packet;
    uint64_t rx_highest_seq;
    uint64_t rx_window;
} GroupMediaPeer;

struct GroupMediaCrypto {
    uint64_t huddle_id;
    uint64_t self_user_id;
    uint8_t public_key[crypto_box_PUBLICKEYBYTES];
    uint8_t secret_key[crypto_box_SECRETKEYBYTES];
    uint32_t tx_epoch;
    uint64_t tx_seq;
    uint8_t tx_key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES];
    GroupMediaPeer peers[GROUP_MEDIA_MAX_PEERS];
};

static void be_put_u32(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static uint32_t be_get_u32(const uint8_t *in) {
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
           ((uint32_t)in[2] << 8) | (uint32_t)in[3];
}

static void group_media_build_nonce(uint64_t huddle_id, uint64_t sender_id, uint32_t epoch,
                                    uint64_t seq,
                                    uint8_t out[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES]) {
    be_put_u64(&out[0], huddle_id);
    be_put_u32(&out[8], epoch);
    be_put_u32(&out[12], (uint32_t)(sender_id ^ (sender_id >> 32)));
    be_put_u64(&out[16], seq);
}

static bool peer_replay_is_allowed(const GroupMediaPeer *peer, uint64_t seq) {
    if (seq == 0) {
        return false;
    }
    if (!peer->rx_has_packet || seq > peer->rx_highest_seq) {
        return true;
    }
    uint64_t delta = peer->rx_highest_seq - seq;
    if (delta >= REPLAY_WINDOW_BITS) {
        return false;
    }
    return (peer->rx_window & (1ULL << delta)) == 0;
}

static void peer_replay_record(GroupMediaPeer *peer, uint64_t seq) {
    if (!peer->rx_has_packet) {
        peer->rx_has_packet = true;
        peer->rx_highest_seq = seq;
        peer->rx_window = 1ULL;
        return;
    }
    if (seq > peer->rx_highest_seq) {
        uint64_t shift = seq - peer->rx_highest_seq;
        if (shift >= REPLAY_WINDOW_BITS) {
            peer->rx_window = 1ULL;
        } else {
            peer->rx_window = (peer->rx_window << shift) | 1ULL;
        }
        peer->rx_highest_seq = seq;
    } else {
        uint64_t delta = peer->rx_highest_seq - seq;
        if (delta < REPLAY_WINDOW_BITS) {
            peer->rx_window |= (1ULL << delta);
        }
    }
}

ErrCode group_media_crypto_create(uint64_t huddle_id, uint64_t self_user_id,
                                  GroupMediaCrypto **out_gmc) {
    if (huddle_id == 0 || self_user_id == 0 || out_gmc == NULL) {
        return ERR_INVALID_ARG;
    }
    GroupMediaCrypto *gmc = sodium_malloc(sizeof(*gmc));
    if (gmc == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memset(gmc, 0, sizeof(*gmc));
    gmc->huddle_id = huddle_id;
    gmc->self_user_id = self_user_id;
    crypto_box_keypair(gmc->public_key, gmc->secret_key);
    gmc->tx_epoch = 1u;
    gmc->tx_seq = 0;
    randombytes_buf(gmc->tx_key, sizeof(gmc->tx_key));
    *out_gmc = gmc;
    return ERR_OK;
}

void group_media_crypto_destroy(GroupMediaCrypto **gmc) {
    if (gmc == NULL || *gmc == NULL) {
        return;
    }
    sodium_free(*gmc);
    *gmc = NULL;
}

void group_media_crypto_public_key(const GroupMediaCrypto *gmc,
                                   uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]) {
    if (gmc != NULL && out_key != NULL) {
        memcpy(out_key, gmc->public_key, CRYPTO_PUBLIC_KEY_BYTES);
    }
}

uint32_t group_media_crypto_epoch(const GroupMediaCrypto *gmc) {
    return (gmc != NULL) ? gmc->tx_epoch : 0u;
}

ErrCode group_media_crypto_rotate(GroupMediaCrypto *gmc) {
    if (gmc == NULL) {
        return ERR_INVALID_ARG;
    }
    if (gmc->tx_epoch == UINT32_MAX) {
        return ERR_CRYPTO;
    }
    gmc->tx_epoch++;
    gmc->tx_seq = 0;
    randombytes_buf(gmc->tx_key, sizeof(gmc->tx_key));
    return ERR_OK;
}

ErrCode group_media_crypto_seal_key(const GroupMediaCrypto *gmc,
                                    const uint8_t peer_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                                    uint8_t out_sealed[GROUP_MEDIA_SEALED_KEY_BYTES]) {
    if (gmc == NULL || peer_pubkey == NULL || out_sealed == NULL) {
        return ERR_INVALID_ARG;
    }
    uint8_t plain[GROUP_KEY_PLAIN_BYTES];
    be_put_u64(&plain[0], gmc->huddle_id);
    be_put_u64(&plain[8], gmc->self_user_id);
    be_put_u32(&plain[16], gmc->tx_epoch);
    memcpy(&plain[20], gmc->tx_key, sizeof(gmc->tx_key));

    uint8_t *nonce = out_sealed;
    randombytes_buf(nonce, crypto_box_NONCEBYTES);
    int rc = crypto_box_easy(&out_sealed[crypto_box_NONCEBYTES], plain, sizeof(plain),
                             nonce, peer_pubkey, gmc->secret_key);
    sodium_memzero(plain, sizeof(plain));
    return (rc == 0) ? ERR_OK : ERR_CRYPTO;
}

static GroupMediaPeer *group_find_or_alloc_peer(GroupMediaCrypto *gmc, uint64_t user_id) {
    GroupMediaPeer *free_slot = NULL;
    for (uint32_t i = 0; i < GROUP_MEDIA_MAX_PEERS; i++) {
        if (gmc->peers[i].is_used && gmc->peers[i].user_id == user_id) {
            return &gmc->peers[i];
        }
        if (!gmc->peers[i].is_used && free_slot == NULL) {
            free_slot = &gmc->peers[i];
        }
    }
    return free_slot;
}

ErrCode group_media_crypto_install_peer_key(GroupMediaCrypto *gmc, uint64_t sender_id,
                                            const uint8_t sender_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                                            const uint8_t sealed[GROUP_MEDIA_SEALED_KEY_BYTES]) {
    if (gmc == NULL || sender_id == 0 || sender_id == gmc->self_user_id ||
        sender_pubkey == NULL || sealed == NULL) {
        return ERR_INVALID_ARG;
    }
    uint8_t plain[GROUP_KEY_PLAIN_BYTES];
    const uint8_t *nonce = sealed;
    const uint8_t *cipher = &sealed[crypto_box_NONCEBYTES];
    size_t cipher_len = GROUP_KEY_PLAIN_BYTES + crypto_box_MACBYTES;
    if (crypto_box_open_easy(plain, cipher, (unsigned long long)cipher_len,
                             nonce, sender_pubkey, gmc->secret_key) != 0) {
        sodium_memzero(plain, sizeof(plain));
        return ERR_CRYPTO;
    }
    uint64_t huddle_id = be_get_u64(&plain[0]);
    uint64_t inner_sender = be_get_u64(&plain[8]);
    uint32_t epoch = be_get_u32(&plain[16]);
    if (huddle_id != gmc->huddle_id || inner_sender != sender_id || epoch == 0) {
        sodium_memzero(plain, sizeof(plain));
        return ERR_CRYPTO;
    }

    GroupMediaPeer *peer = group_find_or_alloc_peer(gmc, sender_id);
    if (peer == NULL) {
        sodium_memzero(plain, sizeof(plain));
        return ERR_LIMIT_REACHED;
    }
    if (peer->is_used && epoch < peer->epoch) {
        sodium_memzero(plain, sizeof(plain));
        return ERR_CRYPTO;  // Refuse key downgrade.
    }
    if (peer->is_used && epoch == peer->epoch) {
        // Same epoch re-delivery: verify key matches, keep replay window.
        bool same = sodium_memcmp(peer->rx_key, &plain[20], sizeof(peer->rx_key)) == 0;
        sodium_memzero(plain, sizeof(plain));
        return same ? ERR_OK : ERR_CRYPTO;
    }
    peer->is_used = true;
    peer->user_id = sender_id;
    peer->epoch = epoch;
    memcpy(peer->rx_key, &plain[20], sizeof(peer->rx_key));
    peer->rx_has_packet = false;
    peer->rx_highest_seq = 0;
    peer->rx_window = 0;
    sodium_memzero(plain, sizeof(plain));
    return ERR_OK;
}

void group_media_crypto_remove_peer(GroupMediaCrypto *gmc, uint64_t sender_id) {
    if (gmc == NULL || sender_id == 0) {
        return;
    }
    for (uint32_t i = 0; i < GROUP_MEDIA_MAX_PEERS; i++) {
        if (gmc->peers[i].is_used && gmc->peers[i].user_id == sender_id) {
            sodium_memzero(&gmc->peers[i], sizeof(gmc->peers[i]));
            return;
        }
    }
}

ErrCode group_media_crypto_seal(GroupMediaCrypto *gmc, uint8_t flags, ByteSlice plain,
                                uint8_t *out, size_t out_cap, size_t *out_len) {
    if (gmc == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (plain.len > GROUP_MEDIA_MAX_PAYLOAD) {
        return ERR_FRAME_TOO_LARGE;
    }
    if (out_cap < plain.len + GROUP_MEDIA_OVERHEAD) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (gmc->tx_seq == UINT64_MAX) {
        return ERR_CRYPTO;
    }
    gmc->tx_seq++;
    uint64_t seq = gmc->tx_seq;

    out[0] = GROUP_MEDIA_MAGIC;
    out[1] = flags;
    be_put_u64(&out[2], gmc->huddle_id);
    be_put_u64(&out[10], gmc->self_user_id);
    be_put_u32(&out[18], gmc->tx_epoch);
    be_put_u64(&out[22], seq);

    uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES];
    group_media_build_nonce(gmc->huddle_id, gmc->self_user_id, gmc->tx_epoch, seq, nonce);

    static const uint8_t EMPTY[1] = {0};
    const uint8_t *src = (plain.ptr != NULL) ? plain.ptr : EMPTY;
    unsigned long long cipher_len = 0;
    int rc = crypto_aead_xchacha20poly1305_ietf_encrypt(
        &out[GROUP_MEDIA_HEADER_BYTES], &cipher_len, src, (unsigned long long)plain.len,
        out, GROUP_MEDIA_HEADER_BYTES, NULL, nonce, gmc->tx_key);
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    *out_len = GROUP_MEDIA_HEADER_BYTES + (size_t)cipher_len;
    return ERR_OK;
}

ErrCode group_media_crypto_open(GroupMediaCrypto *gmc, ByteSlice datagram,
                                uint64_t *out_sender_id, uint8_t *out_flags,
                                uint32_t *out_epoch, uint64_t *out_seq,
                                uint8_t *out, size_t out_cap, size_t *out_len) {
    if (gmc == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    if (datagram.ptr == NULL || datagram.len < GROUP_MEDIA_OVERHEAD ||
        datagram.len > MEDIA_CRYPTO_MAX_DATAGRAM) {
        return ERR_CRYPTO;
    }
    if (datagram.ptr[0] != GROUP_MEDIA_MAGIC) {
        return ERR_CRYPTO;
    }
    uint8_t flags = datagram.ptr[1];
    uint64_t huddle_id = be_get_u64(&datagram.ptr[2]);
    uint64_t sender_id = be_get_u64(&datagram.ptr[10]);
    uint32_t epoch = be_get_u32(&datagram.ptr[18]);
    uint64_t seq = be_get_u64(&datagram.ptr[22]);
    if (huddle_id != gmc->huddle_id || sender_id == 0 || sender_id == gmc->self_user_id) {
        return ERR_CRYPTO;
    }

    GroupMediaPeer *peer = NULL;
    for (uint32_t i = 0; i < GROUP_MEDIA_MAX_PEERS; i++) {
        if (gmc->peers[i].is_used && gmc->peers[i].user_id == sender_id) {
            peer = &gmc->peers[i];
            break;
        }
    }
    if (peer == NULL || peer->epoch != epoch || !peer_replay_is_allowed(peer, seq)) {
        return ERR_CRYPTO;
    }

    size_t cipher_len = datagram.len - GROUP_MEDIA_HEADER_BYTES;
    size_t expected_plain = cipher_len - MEDIA_CRYPTO_TAG_BYTES;
    if (out_cap < expected_plain) {
        return ERR_BUFFER_TOO_SMALL;
    }

    uint8_t nonce[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES];
    group_media_build_nonce(huddle_id, sender_id, epoch, seq, nonce);

    unsigned long long plain_len = 0;
    int rc = crypto_aead_xchacha20poly1305_ietf_decrypt(
        out, &plain_len, NULL, &datagram.ptr[GROUP_MEDIA_HEADER_BYTES],
        (unsigned long long)cipher_len, datagram.ptr, GROUP_MEDIA_HEADER_BYTES,
        nonce, peer->rx_key);
    if (rc != 0) {
        return ERR_CRYPTO;
    }
    peer_replay_record(peer, seq);
    if (out_sender_id != NULL) {
        *out_sender_id = sender_id;
    }
    if (out_flags != NULL) {
        *out_flags = flags;
    }
    if (out_epoch != NULL) {
        *out_epoch = epoch;
    }
    if (out_seq != NULL) {
        *out_seq = seq;
    }
    *out_len = (size_t)plain_len;
    return ERR_OK;
}
