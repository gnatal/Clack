#ifndef CLACK_MEDIA_SCREEN_FRAME_H
#define CLACK_MEDIA_SCREEN_FRAME_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define SCREEN_FRAME_MAX_DIM 8192u

typedef enum {
    SCREEN_PIXEL_BGRX = 0,
    SCREEN_PIXEL_RGBX,
    SCREEN_PIXEL_BGR,
    SCREEN_PIXEL_RGB,
} ScreenPixelFormat;

typedef struct {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
} ScreenRect;

typedef struct {
    ByteSlice pixels;
    ScreenPixelFormat format;
    uint32_t width;
    uint32_t height;
    int32_t stride;
    ScreenRect crop;
} ScreenFrame;

ErrCode screen_frame_check(const ScreenFrame *frame);

ScreenRect screen_frame_fit(uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h);

ErrCode screen_frame_to_i420(const ScreenFrame *frame, uint32_t dst_w, uint32_t dst_h, uint8_t *out_i420,
                             size_t out_cap);

#endif
