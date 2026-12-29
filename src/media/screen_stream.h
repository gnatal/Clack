#ifndef CLACK_MEDIA_SCREEN_STREAM_H
#define CLACK_MEDIA_SCREEN_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct ScreenStream ScreenStream;

typedef void (*ScreenStreamEndedFn)(void *userdata);

typedef struct {
    int fd;
    uint32_t node_id;
    uint32_t target_w;
    uint32_t target_h;
    ScreenStreamEndedFn ended_fn;
    void *userdata;
} ScreenStreamParams;

ErrCode screen_stream_open(const ScreenStreamParams *params, ScreenStream **out_stream);

bool screen_stream_has_ended(const ScreenStream *stream);

ErrCode screen_stream_grab_i420(ScreenStream *stream, uint8_t *out_i420, size_t out_cap);

void screen_stream_close(ScreenStream **stream);

#endif
