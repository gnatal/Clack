#ifndef CLACK_MEDIA_CAPTIONS_H
#define CLACK_MEDIA_CAPTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Opt-in on-device live captions buffer (Part 19).
// Strictly off by default; zero audio ever leaves the device to any cloud API.
// Stores a bounded rolling window of recent locally transcribed lines.

#define CAPTIONS_MAX_LINES      6u
#define CAPTIONS_LINE_BYTES     160u
#define CAPTIONS_SPEAKER_BYTES  40u
#define CAPTIONS_EXPIRE_MS      8000

typedef struct {
    char speaker[CAPTIONS_SPEAKER_BYTES];
    char text[CAPTIONS_LINE_BYTES];
    int64_t created_ms;
    bool is_used;
} CaptionLine;

typedef struct {
    CaptionLine lines[CAPTIONS_MAX_LINES];
    uint32_t count;
    bool enabled;
} CaptionBuffer;

void captions_init(CaptionBuffer *buf);
void captions_clear(CaptionBuffer *buf);
ErrCode captions_push(CaptionBuffer *buf, StrSlice speaker, StrSlice text, int64_t now_ms);
void captions_prune(CaptionBuffer *buf, int64_t now_ms);

// Part 20: opt-in on-device whisper-cli subprocess runner (uses plat_spawn
// with an explicit argv array; never invokes a shell). Transcribes a local
// 16-bit mono PCM buffer or WAV file strictly on-device.
#define CAPTIONS_MAX_PCM_SAMPLES (48000u * 30u)  // At most 30 seconds per clip.

ErrCode captions_transcribe_wav_file(const char *whisper_bin, const char *model_path, const char *wav_path,
                                     char *out_text, size_t out_cap);
ErrCode captions_transcribe_pcm_s16(const char *whisper_bin, const char *model_path, const int16_t *pcm,
                                    size_t sample_count, uint32_t sample_rate, char *out_text, size_t out_cap);

#endif
