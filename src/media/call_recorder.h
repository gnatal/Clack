#ifndef CLACK_MEDIA_CALL_RECORDER_H
#define CLACK_MEDIA_CALL_RECORDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Local call & huddle recorder (Part 19).
// Writes mixed 48 kHz mono PCM audio (and optional I420 video) to a local
// Matroska (.mkv) container via FFmpeg libavformat.
//
// Security invariant: callers MUST broadcast PROTO_HUDDLE_RECORDING in
// PACKET_HUDDLE_STATE whenever a CallRecorder is open so all participants see
// an unmistakable recording indicator.

typedef struct CallRecorder CallRecorder;

// Opens a local .mkv recording at `path`. Set video_w = video_h = 0 for audio-only.
ErrCode call_recorder_open(const char *path, uint32_t sample_rate, uint32_t video_w,
                           uint32_t video_h, CallRecorder **out_rec);

ErrCode call_recorder_write_audio(CallRecorder *rec, const int16_t *pcm, size_t sample_count);
ErrCode call_recorder_write_video_i420(CallRecorder *rec, const uint8_t *i420, uint32_t w,
                                       uint32_t h, int64_t pts_ms);

uint64_t call_recorder_duration_ms(const CallRecorder *rec);
void call_recorder_close(CallRecorder **rec);

#endif
