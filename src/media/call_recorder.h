#ifndef CLACK_MEDIA_CALL_RECORDER_H
#define CLACK_MEDIA_CALL_RECORDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct CallRecorder CallRecorder;

ErrCode call_recorder_open(const char *path, uint32_t sample_rate, uint32_t video_w,
                           uint32_t video_h, CallRecorder **out_rec);

ErrCode call_recorder_write_audio(CallRecorder *rec, const int16_t *pcm, size_t sample_count);
ErrCode call_recorder_write_video_i420(CallRecorder *rec, const uint8_t *i420, uint32_t w,
                                       uint32_t h, int64_t pts_ms);

uint64_t call_recorder_duration_ms(const CallRecorder *rec);
void call_recorder_close(CallRecorder **rec);

#endif
