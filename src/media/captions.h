#ifndef CLACK_MEDIA_CAPTIONS_H
#define CLACK_MEDIA_CAPTIONS_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define CAPTIONS_MAX_LINES      6u
#define CAPTIONS_LINE_BYTES     320u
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
bool captions_prune(CaptionBuffer *buf, int64_t now_ms);

#define CAPTIONS_SAMPLE_RATE     16000u
#define CAPTIONS_MAX_PCM_SAMPLES (CAPTIONS_SAMPLE_RATE * 30u)
#define CAPTIONS_PROGRAM         "whisper-cli"
#define CAPTIONS_PATH_BYTES      512u

typedef struct {
    const char *whisper_bin;
    const char *model_path;
    const atomic_bool *should_cancel;
} CaptionTranscriber;

ErrCode captions_transcribe_pcm_s16(const CaptionTranscriber *transcriber, const int16_t *pcm, size_t sample_count,
                                    char *out_text, size_t out_cap);

#endif
