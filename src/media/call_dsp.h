#ifndef CLACK_MEDIA_CALL_DSP_H
#define CLACK_MEDIA_CALL_DSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Lightweight voice DSP pipeline for Part 6 real-time calls (48 kHz mono,
// 20 ms = 960 samples per frame). Pure C11, zero heap allocations per frame:
//   * 80 Hz DC/rumble high-pass filter.
//   * Acoustic Echo Cancellation (AEC): 16 kHz sub-sampled NLMS adaptive
//     filter (320 taps = 20 ms direct + delay alignment) with double-talk
//     detection and residual echo suppression, subtracted cleanly from the
//     full-band 48 kHz mic signal.
//   * Adaptive noise-floor estimation and soft-knee noise suppression.
//   * Voice Activity Detection (VAD) with hangover for UI speaker highlight.

#define CALL_AUDIO_RATE          48000u
#define CALL_AUDIO_CHANNELS      1u
#define CALL_AUDIO_FRAME_MS      20u
#define CALL_AUDIO_FRAME_SAMPLES 960u   // 48000 * 20 / 1000
#define CALL_DSP_DECIM           3u     // 48 kHz -> 16 kHz for AEC filter.
#define CALL_DSP_SUB_SAMPLES     (CALL_AUDIO_FRAME_SAMPLES / CALL_DSP_DECIM)  // 320
#define CALL_DSP_AEC_TAPS        320u   // 20 ms adaptive impulse response at 16 kHz.
#define CALL_DSP_REF_HIST        (CALL_DSP_AEC_TAPS + CALL_DSP_SUB_SAMPLES)

typedef struct {
    // High-pass filter state (80 Hz @ 48 kHz).
    float hp_prev_in;
    float hp_prev_out;
    // NLMS adaptive echo canceller (16 kHz domain).
    float ref_ring[CALL_DSP_REF_HIST];
    uint32_t ref_write;
    float weights[CALL_DSP_AEC_TAPS];
    float prev_echo_sub;
    float far_energy_ema;
    float near_energy_ema;
    // Adaptive noise suppressor.
    float noise_floor;
    float ns_gain;
    // Voice activity detection (VAD).
    float speech_level;  // Smoothed 0..1 amplitude for UI meter.
    uint32_t vad_hangover_frames;
    bool is_speaking;
    bool aec_enabled;
    bool ns_enabled;
} CallDsp;

void call_dsp_init(CallDsp *dsp);
void call_dsp_reset(CallDsp *dsp);

// Feed one 20 ms frame (960 samples) of far-end audio just sent to speakers.
void call_dsp_feed_speaker(CallDsp *dsp, const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);

// Process one 20 ms frame (960 samples) captured from the microphone in place.
// Updates dsp->is_speaking and dsp->speech_level.
void call_dsp_process_mic(CallDsp *dsp, int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);

// Computes smoothed RMS level (0..1) for a raw 20 ms frame (used for remote
// speaker activity highlight without altering playback audio).
float call_dsp_frame_level(const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]);

#endif
