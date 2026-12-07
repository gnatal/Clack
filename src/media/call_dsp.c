#include "media/call_dsp.h"

#include <math.h>
#include <string.h>

#define HP_ALPHA            0.9895f   // ~80 Hz cutoff at 48 kHz.
#define NLMS_MU             0.35f     // Adaptation step size.
#define NLMS_EPS            1e-4f     // Regularization floor.
#define NLMS_MIN_REF_ENERGY 2e-4f     // Skip adapting during far-end silence.
#define DTD_RATIO           1.6f      // Freeze AEC when near-end >> far-end.
#define NS_MIN_GAIN         0.12f     // -18 dB noise floor attenuation.
#define VAD_THRESHOLD       0.018f    // RMS threshold for active speech.
#define VAD_HANGOVER        12u       // 240 ms hold so indicator stays steady.

static float clampf_unit(float v, float lo, float hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static int16_t float_to_s16(float x) {
    float scaled = x * 32767.0f;
    if (scaled > 32767.0f) {
        return 32767;
    }
    if (scaled < -32768.0f) {
        return -32768;
    }
    return (int16_t)scaled;
}

void call_dsp_init(CallDsp *dsp) {
    if (dsp == NULL) {
        return;
    }
    memset(dsp, 0, sizeof(*dsp));
    dsp->noise_floor = 0.005f;
    dsp->ns_gain = 1.0f;
    dsp->aec_enabled = true;
    dsp->ns_enabled = true;
}

void call_dsp_reset(CallDsp *dsp) {
    if (dsp == NULL) {
        return;
    }
    bool aec = dsp->aec_enabled;
    bool ns = dsp->ns_enabled;
    call_dsp_init(dsp);
    dsp->aec_enabled = aec;
    dsp->ns_enabled = ns;
}

void call_dsp_feed_speaker(CallDsp *dsp, const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]) {
    if (dsp == NULL || samples == NULL) {
        return;
    }
    // 3:1 boxcar decimation (48 kHz -> 16 kHz) into the speaker reference ring.
    float energy = 0.0f;
    for (uint32_t i = 0; i < CALL_DSP_SUB_SAMPLES; i++) {
        uint32_t base = i * CALL_DSP_DECIM;
        float avg = ((float)samples[base] + (float)samples[base + 1u] + (float)samples[base + 2u]) *
                    (1.0f / (3.0f * 32768.0f));
        dsp->ref_ring[dsp->ref_write] = avg;
        dsp->ref_write = (dsp->ref_write + 1u) % CALL_DSP_REF_HIST;
        energy += avg * avg;
    }
    float rms = sqrtf(energy / (float)CALL_DSP_SUB_SAMPLES);
    dsp->far_energy_ema = dsp->far_energy_ema * 0.7f + rms * 0.3f;
}

static void dsp_highpass(CallDsp *dsp, float *buf, uint32_t n) {
    float prev_in = dsp->hp_prev_in;
    float prev_out = dsp->hp_prev_out;
    for (uint32_t i = 0; i < n; i++) {
        float in = buf[i];
        float out = HP_ALPHA * (prev_out + in - prev_in);
        prev_in = in;
        prev_out = out;
        buf[i] = out;
    }
    dsp->hp_prev_in = prev_in;
    dsp->hp_prev_out = prev_out;
}

static void dsp_run_aec(CallDsp *dsp, float *mic_48k) {
    // Compute near-end RMS for double-talk detection.
    float near_sq = 0.0f;
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        near_sq += mic_48k[i] * mic_48k[i];
    }
    float near_rms = sqrtf(near_sq / (float)CALL_AUDIO_FRAME_SAMPLES);
    dsp->near_energy_ema = dsp->near_energy_ema * 0.7f + near_rms * 0.3f;

    bool far_active = dsp->far_energy_ema > 0.004f;
    bool double_talk = far_active && (dsp->near_energy_ema > dsp->far_energy_ema * DTD_RATIO);

    // Start index in ref_ring corresponding to the start of the most recent
    // speaker frame (CALL_DSP_SUB_SAMPLES samples behind ref_write).
    uint32_t frame_start = (dsp->ref_write + CALL_DSP_REF_HIST - CALL_DSP_SUB_SAMPLES) %
                           CALL_DSP_REF_HIST;
    float prev_echo = dsp->prev_echo_sub;

    for (uint32_t i = 0; i < CALL_DSP_SUB_SAMPLES; i++) {
        uint32_t base = i * CALL_DSP_DECIM;
        float mic_sub = (mic_48k[base] + mic_48k[base + 1u] + mic_48k[base + 2u]) * (1.0f / 3.0f);
        uint32_t ref_now = (frame_start + i) % CALL_DSP_REF_HIST;

        // FIR dot product & reference energy over CALL_DSP_AEC_TAPS.
        float echo_est = 0.0f;
        float ref_power = NLMS_EPS;
        for (uint32_t k = 0; k < CALL_DSP_AEC_TAPS; k++) {
            uint32_t idx = (ref_now + CALL_DSP_REF_HIST - k) % CALL_DSP_REF_HIST;
            float x = dsp->ref_ring[idx];
            echo_est += dsp->weights[k] * x;
            ref_power += x * x;
        }
        float err = mic_sub - echo_est;

        // Adapt weights when far-end is active and near-end isn't shouting over it.
        if (far_active && !double_talk && ref_power > NLMS_MIN_REF_ENERGY) {
            float step = (NLMS_MU * err) / ref_power;
            for (uint32_t k = 0; k < CALL_DSP_AEC_TAPS; k++) {
                uint32_t idx = (ref_now + CALL_DSP_REF_HIST - k) % CALL_DSP_REF_HIST;
                dsp->weights[k] = clampf_unit(dsp->weights[k] + step * dsp->ref_ring[idx], -2.0f, 2.0f);
            }
        }

        // Linearly interpolate 16 kHz echo estimate back to 48 kHz and subtract.
        mic_48k[base + 0u] -= prev_echo + (echo_est - prev_echo) * (1.0f / 3.0f);
        mic_48k[base + 1u] -= prev_echo + (echo_est - prev_echo) * (2.0f / 3.0f);
        mic_48k[base + 2u] -= echo_est;
        prev_echo = echo_est;
    }
    dsp->prev_echo_sub = prev_echo;

    // Gentle residual echo suppression when far-end is loud and error is small.
    if (far_active && !double_talk) {
        float post_sq = 0.0f;
        for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
            post_sq += mic_48k[i] * mic_48k[i];
        }
        float post_rms = sqrtf(post_sq / (float)CALL_AUDIO_FRAME_SAMPLES);
        if (post_rms < dsp->far_energy_ema * 0.35f) {
            float atten = clampf_unit(post_rms / (dsp->far_energy_ema * 0.35f + 1e-6f), 0.15f, 1.0f);
            for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
                mic_48k[i] *= atten;
            }
        }
    }
}

static void dsp_run_noise_suppressor(CallDsp *dsp, float *buf, uint32_t n) {
    float sq = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        sq += buf[i] * buf[i];
    }
    float rms = sqrtf(sq / (float)n);

    // Track ambient noise floor quickly downwards, slowly upwards during quiet.
    if (rms < dsp->noise_floor) {
        dsp->noise_floor = dsp->noise_floor * 0.85f + rms * 0.15f;
    } else if (rms < dsp->noise_floor * 2.2f) {
        dsp->noise_floor = dsp->noise_floor * 0.992f + rms * 0.008f;
    }
    dsp->noise_floor = clampf_unit(dsp->noise_floor, 0.0005f, 0.03f);

    // Soft-knee gain based on SNR above noise floor.
    float snr = rms / (dsp->noise_floor + 1e-6f);
    float target_gain = 1.0f;
    if (snr < 1.5f) {
        target_gain = NS_MIN_GAIN;
    } else if (snr < 3.0f) {
        float t = (snr - 1.5f) / 1.5f;
        target_gain = NS_MIN_GAIN + t * (1.0f - NS_MIN_GAIN);
    }

    // Smooth gain attack (fast open) / release (gentle close) per sample.
    float g = dsp->ns_gain;
    float coeff = (target_gain > g) ? 0.02f : 0.003f;
    for (uint32_t i = 0; i < n; i++) {
        g += (target_gain - g) * coeff;
        buf[i] *= g;
    }
    dsp->ns_gain = g;
}

void call_dsp_process_mic(CallDsp *dsp, int16_t samples[CALL_AUDIO_FRAME_SAMPLES]) {
    if (dsp == NULL || samples == NULL) {
        return;
    }
    float buf[CALL_AUDIO_FRAME_SAMPLES];
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        buf[i] = (float)samples[i] * (1.0f / 32768.0f);
    }

    dsp_highpass(dsp, buf, CALL_AUDIO_FRAME_SAMPLES);
    if (dsp->aec_enabled) {
        dsp_run_aec(dsp, buf);
    }
    if (dsp->ns_enabled) {
        dsp_run_noise_suppressor(dsp, buf, CALL_AUDIO_FRAME_SAMPLES);
    }

    // Measure post-processed RMS for VAD and write back to S16.
    float sq = 0.0f;
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        sq += buf[i] * buf[i];
        samples[i] = float_to_s16(buf[i]);
    }
    float rms = sqrtf(sq / (float)CALL_AUDIO_FRAME_SAMPLES);
    float normalized = clampf_unit(rms * 5.0f, 0.0f, 1.0f);
    dsp->speech_level = dsp->speech_level * 0.65f + normalized * 0.35f;

    float vad_thresh = (dsp->noise_floor * 3.0f > VAD_THRESHOLD) ? dsp->noise_floor * 3.0f
                                                                 : VAD_THRESHOLD;
    if (rms >= vad_thresh) {
        dsp->vad_hangover_frames = VAD_HANGOVER;
        dsp->is_speaking = true;
    } else if (dsp->vad_hangover_frames > 0) {
        dsp->vad_hangover_frames--;
        dsp->is_speaking = true;
    } else {
        dsp->is_speaking = false;
    }
}

float call_dsp_frame_level(const int16_t samples[CALL_AUDIO_FRAME_SAMPLES]) {
    if (samples == NULL) {
        return 0.0f;
    }
    float sq = 0.0f;
    for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {
        float x = (float)samples[i] * (1.0f / 32768.0f);
        sq += x * x;
    }
    float rms = sqrtf(sq / (float)CALL_AUDIO_FRAME_SAMPLES);
    return clampf_unit(rms * 5.0f, 0.0f, 1.0f);
}
