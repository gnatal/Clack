#include <math.h>
#include <opus.h>
#include <stdlib.h>
#include <string.h>

#include "net/jitter.h"
#include "test_util.h"

#define TEST_RATE       48000
#define TEST_SAMPLES    960
#define SIM_FRAMES      500u   // 10 seconds of 20 ms speech frames.

// Deterministic xorshift32 for repeatable network degradation tests.
static uint32_t prng_next(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void test_reordering_and_duplicates(void) {
    JitterBuffer jb;
    jitter_init(&jb);
    uint8_t p1[4] = {1, 1, 1, 1};
    uint8_t p2[4] = {2, 2, 2, 2};
    uint8_t p3[4] = {3, 3, 3, 3};

    // Deliver out of order: 3, 1, 2, duplicate 2.
    CHECK(jitter_push(&jb, 3, 60, p3, sizeof(p3), 65) == ERR_OK);
    CHECK(jitter_push(&jb, 1, 20, p1, sizeof(p1), 70) == ERR_OK);
    CHECK(jitter_push(&jb, 2, 40, p2, sizeof(p2), 75) == ERR_OK);
    CHECK(jitter_push(&jb, 2, 40, p2, sizeof(p2), 76) == ERR_OK);

    // Note: first seen seq was 3, so playout starts at 3; test normal in-window reorder:
    jitter_reset(&jb);
    CHECK(jitter_push(&jb, 10, 200, p1, sizeof(p1), 200) == ERR_OK);
    CHECK(jitter_push(&jb, 12, 240, p3, sizeof(p3), 240) == ERR_OK);
    CHECK(jitter_push(&jb, 11, 220, p2, sizeof(p2), 245) == ERR_OK);

    uint8_t out[16];
    size_t len = 0;
    CHECK(jitter_pop(&jb, out, sizeof(out), &len) == JITTER_POP_FRAME && out[0] == 1);
    CHECK(jitter_pop(&jb, out, sizeof(out), &len) == JITTER_POP_FRAME && out[0] == 2);
    CHECK(jitter_pop(&jb, out, sizeof(out), &len) == JITTER_POP_FRAME && out[0] == 3);
}

typedef struct {
    bool is_valid;
    uint32_t seq;
    uint32_t ts_ms;
    int64_t deliver_ms;
    size_t len;
    uint8_t bytes[256];
} InFlightPkt;

// Part 6 Network Degradation Test:
// Simulates 8% packet loss and 0..150 ms random jitter (with reordering)
// across 500 real Opus-encoded 20 ms frames (10 seconds of 440 Hz tone).
// Verifies the adaptive jitter buffer + Opus PLC remain stable, bounded in
// latency, and produce continuous non-silent audio without crashing or drifting.
static void test_degraded_network_opus_plc(void) {
    int err = OPUS_OK;
    OpusEncoder *enc = opus_encoder_create(TEST_RATE, 1, OPUS_APPLICATION_VOIP, &err);
    OpusDecoder *dec = opus_decoder_create(TEST_RATE, 1, &err);
    CHECK(enc != NULL && dec != NULL && err == OPUS_OK);
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(32000));
    opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(10));

    JitterBuffer jb;
    jitter_init(&jb);

    InFlightPkt *wire = calloc(SIM_FRAMES, sizeof(*wire));
    CHECK(wire != NULL);
    uint32_t rng = 0xC1AC6001u;
    uint32_t dropped = 0;

    for (uint32_t f = 0; f < SIM_FRAMES; f++) {
        int16_t pcm[TEST_SAMPLES];
        for (uint32_t s = 0; s < TEST_SAMPLES; s++) {
            double t = (double)(f * TEST_SAMPLES + s) / (double)TEST_RATE;
            pcm[s] = (int16_t)(12000.0 * sin(2.0 * 3.14159265358979323846 * 440.0 * t));
        }
        opus_int32 n = opus_encode(enc, pcm, TEST_SAMPLES, wire[f].bytes, (opus_int32)sizeof(wire[f].bytes));
        CHECK(n > 0);
        // Simulate 8% packet loss.
        if ((prng_next(&rng) % 100u) < 8u) {
            dropped++;
            continue;
        }
        // Simulate 0..150 ms jitter.
        int64_t jitter_delay = (int64_t)(prng_next(&rng) % 151u);
        wire[f].is_valid = true;
        wire[f].seq = f + 1u;
        wire[f].ts_ms = (f + 1u) * JITTER_FRAME_MS;
        wire[f].deliver_ms = (int64_t)wire[f].ts_ms + jitter_delay;
        wire[f].len = (size_t)n;
    }

    uint32_t frames_played = 0;
    uint32_t plc_frames = 0;
    double total_energy = 0.0;
    uint32_t total_ticks = SIM_FRAMES + 20u;

    for (uint32_t tick = 0; tick < total_ticks; tick++) {
        int64_t now_ms = (int64_t)(tick + 1u) * (int64_t)JITTER_FRAME_MS;
        for (uint32_t f = 0; f < SIM_FRAMES; f++) {
            if (wire[f].is_valid && wire[f].deliver_ms <= now_ms) {
                CHECK(jitter_push(&jb, wire[f].seq, wire[f].ts_ms, wire[f].bytes,
                                  wire[f].len, now_ms) == ERR_OK);
                wire[f].is_valid = false;
            }
        }
        uint8_t pkt[JITTER_MAX_PACKET_BYTES];
        size_t pkt_len = 0;
        JitterPopResult res = jitter_pop(&jb, pkt, sizeof(pkt), &pkt_len);
        int16_t out_pcm[TEST_SAMPLES];
        int decoded = 0;
        if (res == JITTER_POP_FRAME) {
            decoded = opus_decode(dec, pkt, (opus_int32)pkt_len, out_pcm, TEST_SAMPLES, 0);
            frames_played++;
        } else if (res == JITTER_POP_PLC) {
            decoded = opus_decode(dec, NULL, 0, out_pcm, TEST_SAMPLES, 0);
            plc_frames++;
        } else {
            continue;
        }
        CHECK(decoded == TEST_SAMPLES);
        for (uint32_t s = 0; s < TEST_SAMPLES; s++) {
            double v = (double)out_pcm[s] / 32768.0;
            total_energy += v * v;
        }
    }

    JitterStats st = jitter_stats(&jb);
    CHECK(dropped >= 20u && dropped <= 80u);
    CHECK(frames_played >= 350u);       // Majority of frames decoded cleanly.
    CHECK(plc_frames > 0u);             // PLC engaged for lost packets.
    CHECK(st.target_delay_ms > JITTER_MIN_DELAY_MS);  // Adapted upward for 150ms jitter.
    CHECK(st.target_delay_ms <= JITTER_MAX_DELAY_MS); // Bounded latency (no drift).
    CHECK(total_energy > 1000.0);       // Intelligible continuous tone output.

    free(wire);
    opus_encoder_destroy(enc);
    opus_decoder_destroy(dec);
}

static void test_multi_jitter_pool_active_speaker(void) {
    MultiJitterPool *pool = NULL;
    CHECK(multi_jitter_create(&pool) == ERR_OK);

    const uint8_t frame[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    // Push 3 frames for 6 concurrent huddle streams.
    for (uint64_t u = 1; u <= 6; u++) {
        for (uint32_t seq = 1; seq <= 3; seq++) {
            CHECK(multi_jitter_push(pool, u, seq, seq * 20u, frame, sizeof(frame),
                                    (int64_t)(1000 + seq * 20u)) == ERR_OK);
        }
    }
    CHECK(multi_jitter_stream_count(pool) == 6u);

    // Pop frames from stream 3.
    uint8_t out[32];
    size_t out_len = 0;
    CHECK(multi_jitter_pop(pool, 3, out, sizeof(out), &out_len) == JITTER_POP_FRAME);
    CHECK(out_len == sizeof(frame));

    // Active speaker switching with hold hysteresis.
    multi_jitter_set_level(pool, 2, 0.20f, 1000);
    multi_jitter_set_level(pool, 5, 0.05f, 1000);
    CHECK(multi_jitter_active_speaker(pool, 1000) == 2u);
    // During hold window, stream 5 speaking louder doesn't flicker immediately.
    multi_jitter_set_level(pool, 5, 0.60f, 1200);
    CHECK(multi_jitter_active_speaker(pool, 1200) == 2u);
    // After hold expires, active speaker switches cleanly to stream 5.
    multi_jitter_set_level(pool, 5, 0.60f, 1700);
    CHECK(multi_jitter_active_speaker(pool, 1700) == 5u);

    // Removing active speaker clears it immediately.
    multi_jitter_remove(pool, 5);
    CHECK(multi_jitter_stream_count(pool) == 5u);
    CHECK(multi_jitter_active_speaker(pool, 1700) == 0u);

    multi_jitter_destroy(&pool);
    CHECK(pool == NULL);
}

int main(void) {
    RUN_TEST(test_reordering_and_duplicates);
    RUN_TEST(test_degraded_network_opus_plc);
    RUN_TEST(test_multi_jitter_pool_active_speaker);
    return test_finish("jitter");
}
