#include "media/avatar.h"

#include <libswscale/swscale.h>
#include <math.h>
#include <string.h>

#include "core/attachment.h"
#include "core/bigbuf.h"
#include "media/sniff.h"

static uint32_t avatar_clamp_u32(uint32_t value, uint32_t low, uint32_t high) {
    if (value < low) {
        return low;
    }
    return (value > high) ? high : value;
}

static ErrCode avatar_scale_square_region(const MediaImage *image, AvatarCrop crop, uint32_t out_px,
                                          MediaImage *out) {
    uint32_t min_dim = (image->width < image->height) ? image->width : image->height;
    AvatarCropRect rect = avatar_crop_rect(crop, image->width, image->height);
    uint32_t side = avatar_clamp_u32((uint32_t)rect.side, 1u, min_dim);
    uint32_t x0 = avatar_clamp_u32((uint32_t)rect.x, 0u, image->width - side);
    uint32_t y0 = avatar_clamp_u32((uint32_t)rect.y, 0u, image->height - side);
    size_t src_pitch = (size_t)image->width * 4u;
    size_t bytes = (size_t)out_px * (size_t)out_px * 4u;
    uint8_t *pixels = bigbuf_alloc(bytes);
    if (pixels == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    struct SwsContext *sws = sws_getContext((int)side, (int)side, AV_PIX_FMT_RGBA, (int)out_px, (int)out_px,
                                            AV_PIX_FMT_RGBA, SWS_BICUBIC, NULL, NULL, NULL);
    if (sws == NULL) {
        bigbuf_free(pixels);
        return ERR_UNSUPPORTED_FORMAT;
    }
    const uint8_t *src[4] = {image->pixels + src_pitch * y0 + (size_t)x0 * 4u, NULL, NULL, NULL};
    int src_stride[4] = {(int)src_pitch, 0, 0, 0};
    uint8_t *dst[4] = {pixels, NULL, NULL, NULL};
    int dst_stride[4] = {(int)(out_px * 4u), 0, 0, 0};
    int rows = sws_scale(sws, src, src_stride, 0, (int)side, dst, dst_stride);
    sws_freeContext(sws);
    if (rows <= 0) {
        bigbuf_free(pixels);
        return ERR_UNSUPPORTED_FORMAT;
    }
    out->pixels = pixels;
    out->width = out_px;
    out->height = out_px;
    return ERR_OK;
}

static ErrCode avatar_check_source(ByteSlice source, size_t max_bytes, uint32_t max_side) {
    if (source.ptr == NULL || source.len == 0) {
        return ERR_INVALID_ARG;
    }
    if (source.len > max_bytes) {
        return ERR_TOO_LARGE;
    }
    size_t head = (source.len < MEDIA_SNIFF_BYTES) ? source.len : MEDIA_SNIFF_BYTES;
    if (media_sniff(bytes_make(source.ptr, head)) != ATTACH_KIND_IMAGE) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    MediaInfo info = {0};
    ErrCode err = media_probe(source, &info);
    if (err != ERR_OK || !info.has_video || info.width == 0 || info.height == 0) {
        return (err == ERR_TOO_LARGE) ? err : ERR_UNSUPPORTED_FORMAT;
    }
    if (info.width > max_side || info.height > max_side) {
        return ERR_TOO_LARGE;
    }
    return ERR_OK;
}

ErrCode media_avatar_decode(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t preview_side,
                            MediaImage *out_image) {
    if (out_image == NULL || preview_side == 0) {
        return ERR_INVALID_ARG;
    }
    *out_image = (MediaImage){0};
    ErrCode err = avatar_check_source(source, max_bytes, max_side);
    if (err != ERR_OK) {
        return err;
    }
    return media_decode_thumbnail(source, preview_side, out_image);
}

ErrCode media_avatar_crop_region(ByteSlice source, size_t max_bytes, uint32_t max_side, AvatarCrop crop,
                                 uint32_t out_px, MediaImage *out_square) {
    if (out_square == NULL || out_px == 0 || out_px > MEDIA_MAX_THUMB_SIDE) {
        return ERR_INVALID_ARG;
    }
    *out_square = (MediaImage){0};
    MediaImage decoded = {0};
    ErrCode err = media_avatar_decode(source, max_bytes, max_side, MEDIA_MAX_THUMB_SIDE, &decoded);
    if (err == ERR_OK) {
        err = avatar_scale_square_region(&decoded, crop, out_px, out_square);
    }
    media_image_free(&decoded);
    return err;
}

ErrCode media_avatar_crop(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t out_px,
                          MediaImage *out_square) {
    return media_avatar_crop_region(source, max_bytes, max_side, avatar_crop_centered(), out_px, out_square);
}

void media_image_mask_circle(MediaImage *image) {
    if (image == NULL || image->pixels == NULL || image->width != image->height || image->width == 0) {
        return;
    }
    float radius = (float)image->width / 2.0f;
    for (uint32_t y = 0; y < image->height; y++) {
        for (uint32_t x = 0; x < image->width; x++) {
            float dx = (float)x + 0.5f - radius;
            float dy = (float)y + 0.5f - radius;
            float coverage = radius - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (coverage >= 1.0f) {
                continue;
            }
            uint8_t *alpha = &image->pixels[((size_t)y * image->width + x) * 4u + 3u];
            float kept = (coverage > 0.0f) ? coverage : 0.0f;
            *alpha = (uint8_t)((float)*alpha * kept);
        }
    }
}
