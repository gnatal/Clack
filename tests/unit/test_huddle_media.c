#include <opus.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "media/call_video.h"
#include "media/huddle_media.h"
#include "net/call_wire.h"
#include "test_util.h"

#define TEMPORARY_ID 5u
#define HUDDLE_ID    900u
#define PEERS        3u
#define SCREEN_W     320u
#define SCREEN_H     180u

typedef struct {
    uint64_t user_id;
    HuddleMedia *media;
    OpusEncoder *opus;
    uint32_t audio_seq;
} Peer;

static void send_key(Peer *from, Peer *to) {
    uint8_t to_key[CRYPTO_PUBLIC_KEY_BYTES];
    uint8_t from_key[CRYPTO_PUBLIC_KEY_BYTES];
    uint8_t sealed[GROUP_MEDIA_SEALED_KEY_BYTES];
    uint32_t epoch = 0;
    huddle_media_public_key(to->media, to_key);
    huddle_media_public_key(from->media, from_key);
    CHECK(huddle_media_seal_key(from->media, to_key, sealed, &epoch) == ERR_OK);
    CHECK(epoch >= 1u);
    CHECK(huddle_media_install_key(to->media, from->user_id, from_key, sealed) == ERR_OK);
}

static void peers_open(Peer peers[PEERS]) {
    for (uint32_t i = 0; i < PEERS; i++) {
        int opus_err = OPUS_OK;
        peers[i] = (Peer){.user_id = 100u + i};
        CHECK(huddle_media_create(HUDDLE_ID, peers[i].user_id, &peers[i].media) == ERR_OK);
        peers[i].opus = opus_encoder_create((opus_int32)CALL_AUDIO_RATE, 1, OPUS_APPLICATION_VOIP, &opus_err);
        CHECK(peers[i].opus != NULL);
    }
    for (uint32_t from = 0; from < PEERS; from++) {
        for (uint32_t to = 0; to < PEERS; to++) {
            if (from != to) {
                send_key(&peers[from], &peers[to]);
            }
        }
    }
}

static void peers_close(Peer peers[PEERS]) {
    for (uint32_t i = 0; i < PEERS; i++) {
        huddle_media_destroy(&peers[i].media);
        CHECK(peers[i].media == NULL);
        opus_encoder_destroy(peers[i].opus);
    }
}

static HuddleReceived deliver(Peer *from, Peer *to, uint8_t flags, ByteSlice plain, int64_t now_ms, ErrCode want) {
    uint8_t wire[CALL_UDP_MAX_DATAGRAM];
    size_t len = 0;
    HuddleReceived got = {0};
    CHECK(huddle_media_seal(from->media, flags, plain, wire, sizeof(wire), &len) == ERR_OK);
    CHECK(huddle_media_receive(to->media, bytes_make(wire, len), now_ms, &got) == want);
    return got;
}

static void send_tone(Peer *from, Peer *to, uint32_t period, int64_t now_ms) {
    int16_t pcm[CALL_AUDIO_FRAME_SAMPLES];
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        pcm[i] = (i % period < period / 2u) ? 6000 : -6000;
    }
    uint8_t plain[CALL_MEDIA_AUDIO_HDR_BYTES + 400] = {(uint8_t)CALL_MEDIA_AUDIO};
    from->audio_seq++;
    plain[3] = (uint8_t)(now_ms >> 8);
    plain[4] = (uint8_t)now_ms;
    plain[7] = (uint8_t)(from->audio_seq >> 8u);
    plain[8] = (uint8_t)from->audio_seq;
    opus_int32 len = opus_encode(from->opus, pcm, (int)CALL_AUDIO_FRAME_SAMPLES,
                                 &plain[CALL_MEDIA_AUDIO_HDR_BYTES], 400);
    CHECK(len > 0);
    (void)deliver(from, to, 0u, bytes_make(plain, CALL_MEDIA_AUDIO_HDR_BYTES + (size_t)len), now_ms, ERR_OK);
}

static float hear(Peer *listener, Peer *first, Peer *second, int64_t *now_ms) {
    float level = 0.0f;
    for (uint32_t i = 0; i < 40u; i++) {
        int16_t pcm[CALL_AUDIO_FRAME_SAMPLES];
        *now_ms += (int64_t)CALL_AUDIO_FRAME_MS;
        if (first != NULL) {
            send_tone(first, listener, 120u, *now_ms);
        }
        if (second != NULL) {
            send_tone(second, listener, 74u, *now_ms);
        }
        (void)huddle_media_mix(listener->media, *now_ms, pcm);
        float sum = 0.0f;
        for (uint32_t s = 0; s < CALL_AUDIO_FRAME_SAMPLES; s++) {
            sum += (float)pcm[s] * (float)pcm[s];
        }
        level = sum / (float)CALL_AUDIO_FRAME_SAMPLES;
    }
    return level;
}

static void test_everyone_is_heard_at_once(void) {
    Peer peers[PEERS];
    peers_open(peers);
    int64_t now_ms = 1000;
    CHECK(hear(&peers[2], NULL, NULL, &now_ms) <= 0.0f);
    CHECK(huddle_media_active_speaker(peers[2].media) == 0u);
    float alone = hear(&peers[2], &peers[0], NULL, &now_ms);
    CHECK(alone > 1000000.0f);
    CHECK(huddle_media_active_speaker(peers[2].media) == peers[0].user_id);
    float together = hear(&peers[2], &peers[0], &peers[1], &now_ms);
    CHECK(together > alone * 1.4f);
    peers_close(peers);
}

static size_t encode_frame(CallVideoEnc *enc, uint8_t *plain, size_t cap, uint8_t frame_id) {
    static uint8_t i420[SCREEN_W * SCREEN_H * 3u / 2u];
    static uint8_t vp8[CALL_VIDEO_MAX_FRAME_BYTES];
    size_t y_bytes = (size_t)SCREEN_W * SCREEN_H;
    size_t len = 0;
    bool is_key = false;
    memset(i420, 90, sizeof(i420));
    CHECK(call_video_enc_encode_i420(enc, i420, i420 + y_bytes, i420 + y_bytes + y_bytes / 4u, (int)SCREEN_W,
                                     (int)(SCREEN_W / 2u), true, vp8, sizeof(vp8), &len, &is_key) == ERR_OK);
    CHECK(len > 0 && CALL_MEDIA_VIDEO_HDR_BYTES + len <= cap);
    if (len == 0 || CALL_MEDIA_VIDEO_HDR_BYTES + len > cap) {
        return 0;
    }
    memset(plain, 0, CALL_MEDIA_VIDEO_HDR_BYTES);
    plain[0] = (uint8_t)CALL_MEDIA_VIDEO_FRAG;
    plain[8] = frame_id;
    plain[12] = 1u;
    plain[13] = (uint8_t)(SCREEN_W >> 8u);
    plain[14] = (uint8_t)(SCREEN_W & 0xFFu);
    plain[16] = (uint8_t)SCREEN_H;
    plain[17] = 1u;
    memcpy(&plain[CALL_MEDIA_VIDEO_HDR_BYTES], vp8, len);
    return CALL_MEDIA_VIDEO_HDR_BYTES + len;
}

static void test_video_and_screen_reach_the_right_tile(void) {
    Peer peers[PEERS];
    CallVideoEnc *enc = NULL;
    static uint8_t frame[CALL_VIDEO_MAX_W * CALL_VIDEO_MAX_H * 3u / 2u];
    uint8_t plain[MEDIA_CRYPTO_MAX_PAYLOAD];
    peers_open(peers);
    CHECK(call_video_enc_create(SCREEN_W, SCREEN_H, &enc) == ERR_OK);

    size_t len = encode_frame(enc, plain, sizeof(plain), 1u);
    CHECK(deliver(&peers[0], &peers[2], MEDIA_FLAG_VIDEO, bytes_make(plain, len), 100, ERR_OK).has_new_frame);
    CHECK(huddle_media_peer_view(peers[2].media, 100u).has_video);
    CHECK(!huddle_media_peer_view(peers[2].media, 100u).is_screen);
    CHECK(!huddle_media_peer_view(peers[2].media, 101u).has_video);

    len = encode_frame(enc, plain, sizeof(plain), 2u);
    (void)deliver(&peers[0], &peers[2], MEDIA_FLAG_VIDEO | MEDIA_FLAG_SCREEN, bytes_make(plain, len), 200, ERR_OK);
    CHECK(huddle_media_peer_view(peers[2].media, 100u).is_screen);

    uint32_t w = 0;
    uint32_t h = 0;
    uint32_t gen = 0;
    CHECK(huddle_media_copy_frame(peers[2].media, 100u, 0u, frame, sizeof(frame), &w, &h, &gen));
    CHECK(w == SCREEN_W && h == SCREEN_H && gen == 2u);
    CHECK(abs((int)frame[0] - 90) < 8);
    CHECK(!huddle_media_copy_frame(peers[2].media, 100u, gen, frame, sizeof(frame), &w, &h, &gen));
    CHECK(!huddle_media_copy_frame(peers[2].media, 100u, 0u, frame, 16u, &w, &h, &gen));

    int16_t pcm[CALL_AUDIO_FRAME_SAMPLES];
    (void)huddle_media_mix(peers[2].media, 10000, pcm);
    CHECK(!huddle_media_peer_view(peers[2].media, 100u).has_video);
    call_video_enc_destroy(&enc);
    peers_close(peers);
}

static void test_bad_packets_are_refused(void) {
    Peer peers[PEERS];
    peers_open(peers);
    uint8_t broken[CALL_MEDIA_VIDEO_HDR_BYTES + 40] = {(uint8_t)CALL_MEDIA_VIDEO_FRAG};
    broken[8] = 1u;
    broken[12] = 1u;
    broken[14] = 64u;
    broken[16] = 64u;
    broken[17] = 1u;
    HuddleReceived got = deliver(&peers[0], &peers[1], MEDIA_FLAG_VIDEO, bytes_make(broken, sizeof(broken)), 1000, ERR_OK);
    CHECK(!got.has_new_frame && got.should_ask_keyframe);
    broken[8] = 2u;
    got = deliver(&peers[0], &peers[1], MEDIA_FLAG_VIDEO, bytes_make(broken, sizeof(broken)), 1100, ERR_OK);
    CHECK(!got.has_new_frame && !got.should_ask_keyframe);
    (void)deliver(&peers[0], &peers[1], 0u, bytes_make(broken, 3u), 1200, ERR_MALFORMED_PACKET);

    uint8_t ask[CALL_MEDIA_HDR_BYTES] = {(uint8_t)CALL_MEDIA_KEYFRAME_REQ};
    CHECK(deliver(&peers[0], &peers[1], MEDIA_FLAG_CONTROL, bytes_make(ask, sizeof(ask)), 1300, ERR_OK).is_keyframe_wanted);
    CHECK(!deliver(&peers[2], &peers[1], MEDIA_FLAG_CONTROL, bytes_make(ask, sizeof(ask)), 1350, ERR_OK).is_keyframe_wanted);

    huddle_media_remove_peer(peers[1].media, peers[0].user_id);
    (void)deliver(&peers[0], &peers[1], MEDIA_FLAG_CONTROL, bytes_make(ask, sizeof(ask)), 2000, ERR_CRYPTO);
    peers_close(peers);
}

static void test_starter_keeps_the_published_key(void) {
    Peer starter = {.user_id = 1u};
    Peer joiner = {.user_id = 2u};
    uint8_t published[CRYPTO_PUBLIC_KEY_BYTES];
    uint8_t after[CRYPTO_PUBLIC_KEY_BYTES];
    CHECK(huddle_media_create(TEMPORARY_ID, starter.user_id, &starter.media) == ERR_OK);
    CHECK(huddle_media_create(HUDDLE_ID, joiner.user_id, &joiner.media) == ERR_OK);
    huddle_media_public_key(starter.media, published);
    CHECK(huddle_media_bind(starter.media, HUDDLE_ID) == ERR_OK);
    huddle_media_public_key(starter.media, after);
    CHECK(memcmp(published, after, sizeof(after)) == 0);
    send_key(&starter, &joiner);
    send_key(&joiner, &starter);
    uint8_t ask[CALL_MEDIA_HDR_BYTES] = {(uint8_t)CALL_MEDIA_KEYFRAME_REQ};
    (void)deliver(&starter, &joiner, MEDIA_FLAG_CONTROL, bytes_make(ask, sizeof(ask)), 1000, ERR_OK);
    CHECK(huddle_media_bind(starter.media, HUDDLE_ID + 1u) == ERR_INVALID_ARG);
    CHECK(huddle_media_bind(joiner.media, 0u) == ERR_INVALID_ARG);
    huddle_media_destroy(&starter.media);
    huddle_media_destroy(&joiner.media);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_everyone_is_heard_at_once);
    RUN_TEST(test_video_and_screen_reach_the_right_tile);
    RUN_TEST(test_bad_packets_are_refused);
    RUN_TEST(test_starter_keeps_the_published_key);
    return test_finish("huddle_media");
}
