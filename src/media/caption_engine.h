#ifndef CLACK_MEDIA_CAPTION_ENGINE_H
#define CLACK_MEDIA_CAPTION_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "media/captions.h"

#define CAPTION_MAX_SPEAKERS 16u
#define CAPTION_MAX_CLIPS    8u
#define CAPTION_MAX_RESULTS  8u

typedef struct CaptionEngine CaptionEngine;

typedef struct {
    uint64_t speaker_id;
    char text[CAPTIONS_LINE_BYTES];
} CaptionResult;

ErrCode caption_engine_create(const char *whisper_bin, const char *model_path, CaptionEngine **out_engine);
void caption_engine_destroy(CaptionEngine **engine);

void caption_engine_push(CaptionEngine *engine, uint64_t speaker_id, const int16_t *frame);
void caption_engine_end_speaker(CaptionEngine *engine, uint64_t speaker_id);
bool caption_engine_take(CaptionEngine *engine, CaptionResult *out);
bool caption_engine_has_failed(CaptionEngine *engine);

#endif
