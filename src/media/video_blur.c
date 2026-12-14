#include "media/video_blur.h"

#include <string.h>

#include "media/call_video.h"

static void blur_plane_separable(const uint8_t *src, uint8_t *dst, uint8_t *tmp,
                                 uint32_t w, uint32_t h, uint32_t radius) {
    uint32_t diam = radius * 2u + 1u;
    // Horizontal pass: src -> tmp
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *row = &src[(size_t)y * (size_t)w];
        uint8_t *trow = &tmp[(size_t)y * (size_t)w];
        uint32_t sum = 0;
        for (int32_t k = -(int32_t)radius; k <= (int32_t)radius; k++) {
            uint32_t idx = (k < 0) ? 0u : ((uint32_t)k >= w ? w - 1u : (uint32_t)k);
            sum += row[idx];
        }
        for (uint32_t x = 0; x < w; x++) {
            trow[x] = (uint8_t)(sum / diam);
            int32_t old_x = (int32_t)x - (int32_t)radius;
            int32_t new_x = (int32_t)x + (int32_t)radius + 1;
            uint32_t oidx = (old_x < 0) ? 0u : (uint32_t)old_x;
            uint32_t nidx = ((uint32_t)new_x >= w) ? (w - 1u) : (uint32_t)new_x;
            sum = sum - row[oidx] + row[nidx];
        }
    }
    // Vertical pass: tmp -> dst
    for (uint32_t x = 0; x < w; x++) {
        uint32_t sum = 0;
        for (int32_t k = -(int32_t)radius; k <= (int32_t)radius; k++) {
            uint32_t idx = (k < 0) ? 0u : ((uint32_t)k >= h ? h - 1u : (uint32_t)k);
            sum += tmp[(size_t)idx * (size_t)w + (size_t)x];
        }
        for (uint32_t y = 0; y < h; y++) {
            dst[(size_t)y * (size_t)w + (size_t)x] = (uint8_t)(sum / diam);
            int32_t old_y = (int32_t)y - (int32_t)radius;
            int32_t new_y = (int32_t)y + (int32_t)radius + 1;
            uint32_t oidx = (old_y < 0) ? 0u : (uint32_t)old_y;
            uint32_t nidx = ((uint32_t)new_y >= h) ? (h - 1u) : (uint32_t)new_y;
            sum = sum - tmp[(size_t)oidx * (size_t)w + (size_t)x] +
                  tmp[(size_t)nidx * (size_t)w + (size_t)x];
        }
    }
}

// Soft portrait foreground mask in [0..256]: 256 = sharp foreground (center/lower
// torso ellipse), 0 = fully blurred background.
static uint32_t portrait_mask_weight(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    float cx = (float)w * 0.5f;
    float cy = (float)h * 0.56f;
    float rx = (float)w * 0.30f;
    float ry = (float)h * 0.44f;
    float dx = ((float)x - cx) / rx;
    float dy = ((float)y - cy) / ry;
    float d2 = dx * dx + dy * dy;
    if (d2 <= 0.64f) {
        return 256u;  // Inside core portrait region: sharp.
    }
    if (d2 >= 1.32f) {
        return 0u;    // Background: full blur.
    }
    float t = (1.32f - d2) / (1.32f - 0.64f);
    return (uint32_t)(t * 256.0f);
}

static void blur_and_blend_plane(uint8_t *plane, uint32_t w, uint32_t h, uint32_t radius,
                                 uint8_t *tmp, uint8_t *blurred) {
    blur_plane_separable(plane, blurred, tmp, w, h, radius);
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = &plane[(size_t)y * (size_t)w];
        const uint8_t *brow = &blurred[(size_t)y * (size_t)w];
        for (uint32_t x = 0; x < w; x++) {
            uint32_t fg = portrait_mask_weight(x, y, w, h);
            if (fg == 256u) {
                continue;
            }
            if (fg == 0u) {
                row[x] = brow[x];
            } else {
                uint32_t bg = 256u - fg;
                row[x] = (uint8_t)((row[x] * fg + brow[x] * bg) >> 8);
            }
        }
    }
}

ErrCode video_blur_i420(uint8_t *i420, uint32_t width, uint32_t height, uint8_t radius,
                        uint8_t *scratch, size_t scratch_cap) {
    if (i420 == NULL || scratch == NULL || width < 16u || height < 16u ||
        width > CALL_VIDEO_MAX_W || height > CALL_VIDEO_MAX_H ||
        (width & 1u) != 0 || (height & 1u) != 0) {
        return ERR_INVALID_ARG;
    }
    if (radius == 0) {
        return ERR_OK;
    }
    if (radius > VIDEO_BLUR_MAX_RADIUS) {
        radius = VIDEO_BLUR_MAX_RADIUS;
    }
    size_t y_size = (size_t)width * (size_t)height;
    if (scratch_cap < y_size * 2u) {
        return ERR_BUFFER_TOO_SMALL;
    }

    uint8_t *tmp = scratch;
    uint8_t *blurred = &scratch[y_size];
    blur_and_blend_plane(i420, width, height, radius, tmp, blurred);

    uint32_t cw = width / 2u;
    uint32_t ch = height / 2u;
    uint32_t cr = (radius / 2u > 0u) ? (radius / 2u) : 1u;
    size_t uv_size = (size_t)cw * (size_t)ch;
    blur_and_blend_plane(&i420[y_size], cw, ch, cr, tmp, blurred);
    blur_and_blend_plane(&i420[y_size + uv_size], cw, ch, cr, tmp, blurred);
    return ERR_OK;
}
