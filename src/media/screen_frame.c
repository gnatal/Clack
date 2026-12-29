#include "media/screen_frame.h"

#include <stdbool.h>
#include <string.h>

#include <libswscale/swscale.h>

#include "media/call_video.h"

#define FIT_X_ALIGN 16u
#define SIMD_PIXELS 16u

static uint32_t pixel_bytes(ScreenPixelFormat format) {
    switch (format) {
        case SCREEN_PIXEL_BGRX:
        case SCREEN_PIXEL_RGBX:
            return 4u;
        case SCREEN_PIXEL_BGR:
        case SCREEN_PIXEL_RGB:
            return 3u;
    }
    return 0u;
}

static enum AVPixelFormat pixel_av_format(ScreenPixelFormat format) {
    switch (format) {
        case SCREEN_PIXEL_BGRX:
            return AV_PIX_FMT_BGR0;
        case SCREEN_PIXEL_RGBX:
            return AV_PIX_FMT_RGB0;
        case SCREEN_PIXEL_BGR:
            return AV_PIX_FMT_BGR24;
        case SCREEN_PIXEL_RGB:
            return AV_PIX_FMT_RGB24;
    }
    return AV_PIX_FMT_NONE;
}

static bool is_span_inside(uint32_t start, uint32_t len, uint32_t limit) {
    return len >= 2u && start < limit && len <= limit - start;
}

ErrCode screen_frame_check(const ScreenFrame *frame) {
    if (frame == NULL || frame->pixels.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    uint32_t bpp = pixel_bytes(frame->format);
    if (bpp == 0u) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    if (frame->width > SCREEN_FRAME_MAX_DIM || frame->height > SCREEN_FRAME_MAX_DIM) {
        return ERR_TOO_LARGE;
    }
    if (!is_span_inside(frame->crop.x, frame->crop.w, frame->width) ||
        !is_span_inside(frame->crop.y, frame->crop.h, frame->height)) {
        return ERR_MALFORMED_PACKET;
    }
    uint64_t row_bytes = (uint64_t)frame->width * bpp;
    if (frame->stride <= 0 || (uint64_t)frame->stride < row_bytes) {
        return ERR_MALFORMED_PACKET;
    }
    uint64_t needed = (uint64_t)frame->stride * (frame->height - 1u) + row_bytes;
    return (needed <= frame->pixels.len) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

static uint32_t round_down(uint32_t value, uint32_t multiple) {
    return value - value % multiple;
}

ScreenRect screen_frame_fit(uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h) {
    ScreenRect fit = {.w = dst_w, .h = dst_h};
    if (src_w == 0u || src_h == 0u) {
        return fit;
    }
    uint64_t wide = (uint64_t)src_w * dst_h;
    uint64_t tall = (uint64_t)src_h * dst_w;
    if (wide > tall) {
        fit.h = round_down((uint32_t)(tall / src_w), 2u);
    } else if (tall > wide) {
        fit.w = round_down((uint32_t)(wide / src_h), 2u);
    }
    fit.w = (fit.w < 2u) ? 2u : fit.w;
    fit.h = (fit.h < 2u) ? 2u : fit.h;
    fit.x = round_down((dst_w - fit.w) / 2u, FIT_X_ALIGN);
    fit.y = round_down((dst_h - fit.h) / 2u, 2u);
    return fit;
}

ErrCode screen_frame_to_i420(const ScreenFrame *frame, uint32_t dst_w, uint32_t dst_h, uint8_t *out_i420,
                             size_t out_cap) {
    ErrCode err = screen_frame_check(frame);
    if (err != ERR_OK) {
        return err;
    }
    if (out_i420 == NULL || dst_w < 16u || dst_h < 16u || dst_w > CALL_VIDEO_MAX_W || dst_h > CALL_VIDEO_MAX_H ||
        (dst_w & 1u) != 0 || (dst_h & 1u) != 0) {
        return ERR_INVALID_ARG;
    }
    size_t y_bytes = (size_t)dst_w * dst_h;
    size_t uv_bytes = y_bytes / 4u;
    if (out_cap < y_bytes + uv_bytes * 2u) {
        return ERR_BUFFER_TOO_SMALL;
    }
    ScreenRect crop = frame->crop;
    if (crop.w % SIMD_PIXELS != 0u && crop.h > 2u) {
        crop.h--;
    }
    ScreenRect fit = screen_frame_fit(crop.w, crop.h, dst_w, dst_h);
    struct SwsContext *sws = sws_getContext((int)crop.w, (int)crop.h, pixel_av_format(frame->format), (int)fit.w,
                                            (int)fit.h, AV_PIX_FMT_YUV420P, SWS_BILINEAR, NULL, NULL, NULL);
    if (sws == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    memset(out_i420, 0x10, y_bytes);
    memset(&out_i420[y_bytes], 0x80, uv_bytes * 2u);

    size_t src_at = (size_t)crop.y * (size_t)frame->stride + (size_t)crop.x * pixel_bytes(frame->format);
    size_t uv_stride = dst_w / 2u;
    size_t uv_at = (size_t)(fit.y / 2u) * uv_stride + fit.x / 2u;
    const uint8_t *src[4] = {&frame->pixels.ptr[src_at], NULL, NULL, NULL};
    const int src_strides[4] = {frame->stride, 0, 0, 0};
    uint8_t *dst[4] = {&out_i420[(size_t)fit.y * dst_w + fit.x], &out_i420[y_bytes + uv_at],
                       &out_i420[y_bytes + uv_bytes + uv_at], NULL};
    const int dst_strides[4] = {(int)dst_w, (int)uv_stride, (int)uv_stride, 0};
    int rows = sws_scale(sws, src, src_strides, 0, (int)crop.h, dst, dst_strides);
    sws_freeContext(sws);
    return (rows > 0) ? ERR_OK : ERR_IO;
}
