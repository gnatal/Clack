#include <string.h>

#include "crypto/crypto.h"
#include "crypto/media_crypto.h"
#include "net/protocol.h"
#include "test_util.h"

#define CHECK_ERR(expr, want) CHECK((expr) == (want))

static void exchange_keys(GroupMediaCrypto *peers[6], uint64_t ids[6], uint32_t count) {
    uint8_t pubs[6][CRYPTO_PUBLIC_KEY_BYTES];
    for (uint32_t i = 0; i < count; i++) {
        group_media_crypto_public_key(peers[i], pubs[i]);
    }
    for (uint32_t s = 0; s < count; s++) {
        for (uint32_t r = 0; r < count; r++) {
            if (s == r) {
                continue;
            }
            uint8_t sealed[GROUP_MEDIA_SEALED_KEY_BYTES];
            CHECK_ERR(group_media_crypto_seal_key(peers[s], pubs[r], sealed), ERR_OK);
            CHECK_ERR(group_media_crypto_install_peer_key(peers[r], ids[s], pubs[s], sealed),
                      ERR_OK);
        }
    }
}

static void test_six_party_encrypt_and_replay(void) {
    const uint64_t huddle_id = 42u;
    uint64_t ids[6] = {101, 102, 103, 104, 105, 106};
    GroupMediaCrypto *peers[6] = {0};
    for (uint32_t i = 0; i < 6; i++) {
        CHECK_ERR(group_media_crypto_create(huddle_id, ids[i], &peers[i]), ERR_OK);
        CHECK(group_media_crypto_epoch(peers[i]) == 1u);
    }
    exchange_keys(peers, ids, 6);

    // Peer 0 seals an audio frame and a screen-share frame; peers 1..5 open them.
    const uint8_t payload[] = "opus-frame-hello-huddle";
    uint8_t dg[MEDIA_CRYPTO_MAX_DATAGRAM];
    size_t dg_len = 0;
    CHECK_ERR(group_media_crypto_seal(peers[0], MEDIA_FLAG_SCREEN,
                                      bytes_make(payload, sizeof(payload)),
                                      dg, sizeof(dg), &dg_len),
              ERR_OK);
    CHECK(dg_len == sizeof(payload) + GROUP_MEDIA_OVERHEAD);
    CHECK(dg[0] == GROUP_MEDIA_MAGIC);

    for (uint32_t r = 1; r < 6; r++) {
        uint64_t sender_id = 0, seq = 0;
        uint8_t flags = 0;
        uint32_t epoch = 0;
        uint8_t plain[128];
        size_t plain_len = 0;
        CHECK_ERR(group_media_crypto_open(peers[r], bytes_make(dg, dg_len),
                                          &sender_id, &flags, &epoch, &seq,
                                          plain, sizeof(plain), &plain_len),
                  ERR_OK);
        CHECK(sender_id == ids[0]);
        CHECK(flags == MEDIA_FLAG_SCREEN);
        CHECK(epoch == 1u);
        CHECK(seq == 1u);
        CHECK(plain_len == sizeof(payload));
        CHECK(memcmp(plain, payload, sizeof(payload)) == 0);

        // Replay of seq 1 must be rejected!
        CHECK_ERR(group_media_crypto_open(peers[r], bytes_make(dg, dg_len),
                                          &sender_id, &flags, &epoch, &seq,
                                          plain, sizeof(plain), &plain_len),
                  ERR_CRYPTO);
    }

    // Tampering with header flags (bound as AAD) must fail authentication.
    uint8_t dg2[MEDIA_CRYPTO_MAX_DATAGRAM];
    size_t dg2_len = 0;
    CHECK_ERR(group_media_crypto_seal(peers[0], MEDIA_FLAG_VIDEO,
                                      bytes_make(payload, sizeof(payload)),
                                      dg2, sizeof(dg2), &dg2_len),
              ERR_OK);
    dg2[1] ^= MEDIA_FLAG_SCREEN;
    uint8_t out[128];
    size_t out_len = 0;
    CHECK_ERR(group_media_crypto_open(peers[1], bytes_make(dg2, dg2_len),
                                      NULL, NULL, NULL, NULL, out, sizeof(out), &out_len),
              ERR_CRYPTO);

    for (uint32_t i = 0; i < 6; i++) {
        group_media_crypto_destroy(&peers[i]);
        CHECK(peers[i] == NULL);
    }
}

static void test_join_leave_key_rotation(void) {
    const uint64_t huddle_id = 99u;
    uint64_t ids[3] = {1, 2, 3};
    GroupMediaCrypto *peers[3] = {0};
    uint8_t pubs[3][CRYPTO_PUBLIC_KEY_BYTES];
    for (uint32_t i = 0; i < 3; i++) {
        CHECK_ERR(group_media_crypto_create(huddle_id, ids[i], &peers[i]), ERR_OK);
        group_media_crypto_public_key(peers[i], pubs[i]);
    }
    // Initial epoch 1 shared among 0, 1, 2.
    for (uint32_t s = 0; s < 3; s++) {
        for (uint32_t r = 0; r < 3; r++) {
            if (s == r) {
                continue;
            }
            uint8_t sealed[GROUP_MEDIA_SEALED_KEY_BYTES];
            CHECK_ERR(group_media_crypto_seal_key(peers[s], pubs[r], sealed), ERR_OK);
            CHECK_ERR(group_media_crypto_install_peer_key(peers[r], ids[s], pubs[s], sealed), ERR_OK);
        }
    }

    // Save epoch 1 sealed key from peer 0 to test downgrade rejection later.
    uint8_t old_sealed[GROUP_MEDIA_SEALED_KEY_BYTES];
    CHECK_ERR(group_media_crypto_seal_key(peers[0], pubs[1], old_sealed), ERR_OK);

    // Peer 2 leaves! Peer 0 & 1 remove peer 2 and rotate to epoch 2.
    group_media_crypto_remove_peer(peers[0], ids[2]);
    group_media_crypto_remove_peer(peers[1], ids[2]);
    CHECK_ERR(group_media_crypto_rotate(peers[0]), ERR_OK);
    CHECK(group_media_crypto_epoch(peers[0]) == 2u);

    uint8_t new_sealed[GROUP_MEDIA_SEALED_KEY_BYTES];
    CHECK_ERR(group_media_crypto_seal_key(peers[0], pubs[1], new_sealed), ERR_OK);
    CHECK_ERR(group_media_crypto_install_peer_key(peers[1], ids[0], pubs[0], new_sealed), ERR_OK);

    // Downgrade to epoch 1 must be refused.
    CHECK_ERR(group_media_crypto_install_peer_key(peers[1], ids[0], pubs[0], old_sealed), ERR_CRYPTO);

    // Peer 0 seals an epoch 2 packet. Peer 1 opens it; departed Peer 2 CANNOT!
    const uint8_t msg[] = "after-leave-secret";
    uint8_t dg[MEDIA_CRYPTO_MAX_DATAGRAM];
    size_t dg_len = 0;
    CHECK_ERR(group_media_crypto_seal(peers[0], 0, bytes_make(msg, sizeof(msg)),
                                      dg, sizeof(dg), &dg_len),
              ERR_OK);

    uint8_t plain[64];
    size_t plain_len = 0;
    uint32_t epoch = 0;
    CHECK_ERR(group_media_crypto_open(peers[1], bytes_make(dg, dg_len),
                                      NULL, NULL, &epoch, NULL, plain, sizeof(plain), &plain_len),
              ERR_OK);
    CHECK(epoch == 2u);
    CHECK(plain_len == sizeof(msg) && memcmp(plain, msg, sizeof(msg)) == 0);

    // Departed Peer 2 still holds epoch 1 -> rejected!
    CHECK_ERR(group_media_crypto_open(peers[2], bytes_make(dg, dg_len),
                                      NULL, NULL, NULL, NULL, plain, sizeof(plain), &plain_len),
              ERR_CRYPTO);

    // Departed Peer 2 sends a packet -> Peer 0 removed Peer 2 -> rejected!
    uint8_t rogue[MEDIA_CRYPTO_MAX_DATAGRAM];
    size_t rogue_len = 0;
    CHECK_ERR(group_media_crypto_seal(peers[2], 0, bytes_make(msg, sizeof(msg)),
                                      rogue, sizeof(rogue), &rogue_len),
              ERR_OK);
    CHECK_ERR(group_media_crypto_open(peers[0], bytes_make(rogue, rogue_len),
                                      NULL, NULL, NULL, NULL, plain, sizeof(plain), &plain_len),
              ERR_CRYPTO);

    for (uint32_t i = 0; i < 3; i++) {
        group_media_crypto_destroy(&peers[i]);
    }
}

static void test_protocol_v17_huddle_packets(void) {
    uint8_t wire[1024];
    size_t len = 0;

    // PACKET_HUDDLE_START round-trip
    Packet p = {0};
    p.type = PACKET_HUDDLE_START;
    p.data.huddle_start.channel_id = 77;
    p.data.huddle_start.thread_id = 500;
    p.data.huddle_start.want_video = true;
    memset(p.data.huddle_start.media_pubkey, 0xAB, PROTO_KEY_BYTES);
    CHECK_ERR(proto_packet_encode(&p, wire, sizeof(wire), &len), ERR_OK);
    Packet out = {0};
    CHECK_ERR(proto_packet_decode(bytes_make(wire, len), PROTO_DIR_TO_SERVER, &out), ERR_OK);
    CHECK(out.type == PACKET_HUDDLE_START);
    CHECK(out.data.huddle_start.channel_id == 77);
    CHECK(out.data.huddle_start.thread_id == 500);
    CHECK(out.data.huddle_start.want_video == true);

    // PACKET_HUDDLE_STATE bidirectional + invalid flag rejection
    memset(&p, 0, sizeof(p));
    p.type = PACKET_HUDDLE_STATE;
    p.data.huddle_state.huddle_id = 9;
    p.data.huddle_state.user_id = 42;
    p.data.huddle_state.thread_id = 500;
    p.data.huddle_state.state_flags = PROTO_HUDDLE_RECORDING | PROTO_HUDDLE_SCREEN;
    CHECK_ERR(proto_packet_encode(&p, wire, sizeof(wire), &len), ERR_OK);
    CHECK_ERR(proto_packet_decode(bytes_make(wire, len), PROTO_DIR_TO_CLIENT, &out), ERR_OK);
    CHECK(out.data.huddle_state.state_flags == (PROTO_HUDDLE_RECORDING | PROTO_HUDDLE_SCREEN));
    p.data.huddle_state.state_flags = 0x80u;  // Unknown flag bit.
    CHECK_ERR(proto_packet_encode(&p, wire, sizeof(wire), &len), ERR_INVALID_ARG);

    // PACKET_HUDDLE_PARTICIPANTS round-trip with 3 members
    memset(&p, 0, sizeof(p));
    p.type = PACKET_HUDDLE_PARTICIPANTS;
    p.data.huddle_participants.huddle_id = 9;
    p.data.huddle_participants.channel_id = 77;
    p.data.huddle_participants.thread_id = 500;
    p.data.huddle_participants.relay_udp_port = 7200;
    memset(p.data.huddle_participants.relay_token, 0x55, PROTO_RELAY_TOKEN_BYTES);
    p.data.huddle_participants.count = 3;
    for (uint8_t i = 0; i < 3; i++) {
        p.data.huddle_participants.members[i].user_id = (uint64_t)(i + 1u);
        p.data.huddle_participants.members[i].state_flags = PROTO_HUDDLE_VIDEO;
        memset(p.data.huddle_participants.members[i].media_pubkey, (int)(0x10 + i), PROTO_KEY_BYTES);
    }
    CHECK_ERR(proto_packet_encode(&p, wire, sizeof(wire), &len), ERR_OK);
    CHECK_ERR(proto_packet_decode(bytes_make(wire, len), PROTO_DIR_TO_CLIENT, &out), ERR_OK);
    CHECK(out.data.huddle_participants.count == 3);
    CHECK(out.data.huddle_participants.relay_udp_port == 7200);
    CHECK(out.data.huddle_participants.members[2].user_id == 3);
}

int main(void) {
    CHECK_ERR(crypto_init(), ERR_OK);
    RUN_TEST(test_six_party_encrypt_and_replay);
    RUN_TEST(test_join_leave_key_rotation);
    RUN_TEST(test_protocol_v17_huddle_packets);
    return test_finish("group_media_crypto");
}
