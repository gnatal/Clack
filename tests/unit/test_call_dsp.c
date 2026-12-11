#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "media/call_dsp.h"
#include "media/call_video.h"
#include "test_util.h"

static double frame_rms(const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]) {
    double sq = 0.0;
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        double v = (double)samples[i] / 32768.0;
        sq += v * v;
    }
    return sqrt(sq / (double)CALL_AUDIO_FRAME_SAMPLES);
}

static void test_aec_reduces_speaker_echo(void) {
    CallDsp dsp;
    call_dsp_init(&dsp);
    dsp.ns_enabled = false;  // Isolate AEC convergence measurement.

    double initial_echo_rms = 0.0;
    double converged_echo_rms = 0.0;
    uint32_t rng = 0x12345678u;

    for (uint32_t f = 0; f < 80u; f++) {
        int16_t spk[CALL_AUDIO_FRAME_SAMPLES];
        int16_t mic[CALL_AUDIO_FRAME_SAMPLES];
        for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
            // Broadband speech-like signal (sum of tones + low-passed noise).
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            double t = (double)(f * CALL_AUDIO_FRAME_SAMPLES + i) / (double)CALL_AUDIO_RATE;
            double s = 0.35 * sin(2.0 * 3.1415926535 * 300.0 * t) +
                       0.25 * sin(2.0 * 3.1415926535 * 720.0 * t) +
                       0.15 * ((double)((int32_t)(rng & 0xFFFFu) - 32768) / 32768.0);
            spk[i] = (int16_t)(s * 24000.0);
        }
        // Synthetic room echo: 60% amplitude delayed by 12 samples (0.25 ms).
        for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
            int32_t echo = (i >= 12u) ? (int32_t)spk[i - 12u] * 6 / 10 : 0;
            mic[i] = (int16_t)echo;
        }
        double before = frame_rms(mic);
        call_dsp_feed_speaker(&dsp, spk);
        call_dsp_process_mic(&dsp, mic);
        double after = frame_rms(mic);
        if (f == 0) {
            initial_echo_rms = before;
        }
        if (f >= 60u) {
            converged_echo_rms += after / 20.0;
        }
    }
    // Expect at least 65% echo amplitude reduction (> 9 dB) after NLMS convergence.
    CHECK(initial_echo_rms > 0.1);
    CHECK(converged_echo_rms < initial_echo_rms * 0.35);
}

static void test_noise_suppression_and_vad(void) {
    CallDsp dsp;
    call_dsp_init(&dsp);

    // 1. Quiet silence -> VAD false.
    int16_t silent[CALL_AUDIO_FRAME_SAMPLES];
    memset(silent, 0, sizeof(silent));
    for (int i = 0; i < 20; i++) {
        call_dsp_process_mic(&dsp, silent);
    }
    CHECK(!dsp.is_speaking);

    // 2. Loud voice tone -> VAD true and speech passes through.
    int16_t speech[CALL_AUDIO_FRAME_SAMPLES];
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        double t = (double)i / (double)CALL_AUDIO_RATE;
        speech[i] = (int16_t)(16000.0 * sin(2.0 * 3.1415926535 * 500.0 * t));
    }
    call_dsp_process_mic(&dsp, speech);
    CHECK(dsp.is_speaking);
    CHECK(frame_rms(speech) > 0.15);

    // 3. Extreme clamping values never overflow or produce NaN.
    int16_t extreme[CALL_AUDIO_FRAME_SAMPLES];
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        extreme[i] = (i & 1u) ? INT16_MAX : INT16_MIN;
    }
    call_dsp_feed_speaker(&dsp, extreme);
    call_dsp_process_mic(&dsp, extreme);
    CHECK(dsp.speech_level >= 0.0f && dsp.speech_level <= 1.0f);
}

static void test_vp8_roundtrip_and_reassembly(void) {
    CallVideoEnc *enc = NULL;
    CallVideoDec *dec = NULL;
    CHECK(call_video_enc_create(320, 180, &enc) == ERR_OK);
    CHECK(call_video_dec_create(&dec) == ERR_OK);

    size_t y_bytes = 320u * 180u;
    size_t uv_bytes = 160u * 90u;
    uint8_t *i420 = calloc(1, y_bytes + 2u * uv_bytes);
    uint8_t *decoded = calloc(1, y_bytes + 2u * uv_bytes);
    uint8_t *vp8 = calloc(1, CALL_VIDEO_MAX_FRAME_BYTES);
    uint8_t *reasm_buf = calloc(1, CALL_VIDEO_MAX_FRAME_BYTES);
    CHECK(i420 != NULL && decoded != NULL && vp8 != NULL && reasm_buf != NULL);

    // Paint a non-trivial gradient pattern so VP8 produces a multi-fragment keyframe.
    for (uint32_t y = 0; y < 180; y++) {
        for (uint32_t x = 0; x < 320; x++) {
            i420[y * 320u + x] = (uint8_t)((x * 3u + y * 5u) & 0xFFu);
        }
    }
    memset(i420 + y_bytes, 128, 2u * uv_bytes);

    size_t vp8_len = 0;
    bool is_kf = false;
    CHECK(call_video_enc_encode_i420(enc, i420, i420 + y_bytes, i420 + y_bytes + uv_bytes,
                                     320, 160, true, vp8, CALL_VIDEO_MAX_FRAME_BYTES,
                                     &vp8_len, &is_kf) == ERR_OK);
    CHECK(vp8_len > 0 && is_kf);

    // Fragment and deliver in reverse order through CallVideoReasm.
    CallVideoReasm reasm;
    call_video_reasm_reset(&reasm);
    uint16_t frag_count = (uint16_t)((vp8_len + CALL_VIDEO_FRAG_MAX_BYTES - 1u) /
                                     CALL_VIDEO_FRAG_MAX_BYTES);
    CHECK(frag_count >= 1u && frag_count <= CALL_VIDEO_MAX_FRAGS);

    bool assembled = false;
    size_t reasm_len = 0;
    for (int i = (int)frag_count - 1; i >= 0; i--) {
        size_t off = (size_t)i * CALL_VIDEO_FRAG_MAX_BYTES;
        size_t chunk = vp8_len - off;
        if (chunk > CALL_VIDEO_FRAG_MAX_BYTES) {
            chunk = CALL_VIDEO_FRAG_MAX_BYTES;
        }
        bool dropped = false;
        assembled = call_video_reasm_push(&reasm, 1u, (uint16_t)i, frag_count, 320, 180, is_kf,
                                          &vp8[off], chunk, reasm_buf, CALL_VIDEO_MAX_FRAME_BYTES,
                                          &reasm_len, &dropped);
        CHECK(!dropped);
    }
    CHECK(assembled && reasm_len == vp8_len && memcmp(reasm_buf, vp8, vp8_len) == 0);

    // Decode the reassembled VP8 bitstream.
    uint32_t out_w = 0, out_h = 0;
    CHECK(call_video_dec_decode(dec, reasm_buf, reasm_len, decoded,
                                y_bytes + 2u * uv_bytes, &out_w, &out_h) == ERR_OK);
    CHECK(out_w == 320u && out_h == 180u);

    // Verify dropped-frame detection triggers keyframe request signal.
    uint8_t dummy[16] = {1};
    bool dropped = false;
    CHECK(!call_video_reasm_push(&reasm, 2u, 0, 2, 320, 180, false, dummy, sizeof(dummy),
                                 reasm_buf, CALL_VIDEO_MAX_FRAME_BYTES, &reasm_len, &dropped));
    CHECK(!dropped);
    CHECK(!call_video_reasm_push(&reasm, 3u, 0, 2, 320, 180, false, dummy, sizeof(dummy),
                                 reasm_buf, CALL_VIDEO_MAX_FRAME_BYTES, &reasm_len, &dropped));
    CHECK(dropped);

    free(i420);
    free(decoded);
    free(vp8);
    free(reasm_buf);
    call_video_enc_destroy(&enc);
    call_video_dec_destroy(&dec);
}

int main(void) {
    RUN_TEST(test_aec_reduces_speaker_echo);
    RUN_TEST(test_noise_suppression_and_vad);
    RUN_TEST(test_vp8_roundtrip_and_reassembly);
    return test_finish("call_dsp");
}
