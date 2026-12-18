#ifndef CLACK_MEDIA_CALL_DSP_H
#define CLACK_MEDIA_CALL_DSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CALL_AUDIO_RATE          48000u
#define CALL_AUDIO_CHANNELS      1u
#define CALL_AUDIO_FRAME_MS      20u
#define CALL_AUDIO_FRAME_SAMPLES 960u
#define CALL_DSP_DECIM           3u
#define CALL_DSP_SUB_SAMPLES     (CALL_AUDIO_FRAME_SAMPLES / CALL_DSP_DECIM)
#define CALL_DSP_AEC_TAPS        320u
#define CALL_DSP_REF_HIST        (CALL_DSP_AEC_TAPS + CALL_DSP_SUB_SAMPLES)

typedef struct {
    float hp_prev_in;
    float hp_prev_out;
    float ref_ring[CALL_DSP_REF_HIST];
    uint32_t ref_write;
    float weights[CALL_DSP_AEC_TAPS];
    float prev_echo_sub;
    float far_energy_ema;
    float near_energy_ema;
    float noise_floor;
    float ns_gain;
    float speech_level;
    uint32_t vad_hangover_frames;
    bool is_speaking;
    bool aec_enabled;
    bool ns_enabled;
} CallDsp;

void call_dsp_init(CallDsp *dsp);
void call_dsp_reset(CallDsp *dsp);

void call_dsp_feed_speaker(CallDsp *dsp, const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);

void call_dsp_process_mic(CallDsp *dsp, int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);

float call_dsp_frame_level(const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);

#endif
