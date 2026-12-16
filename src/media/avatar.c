// Profile pictures: square crop, scaling, PNG re-encode, circle mask.

#include "media/avatar.h"

#include <libswscale/swscale.h>
#include <math.h>
#include <string.h>

#include "core/attachment.h"
#include "core/bigbuf.h"
#include "core/profile.h"
#include "media/sniff.h"

// Takes a zoom/pan square crop of `image` and scales it to out_px.
static ErrCode avatar_scale_square_region(const MediaImage *image, float zoom, float pan_x, float pan_y,
                                          uint32_t out_px, MediaImage *out) {
    if (zoom < 1.0f) {
        zoom = 1.0f;
    } else if (zoom > 4.0f) {
        zoom = 4.0f;
    }
    if (pan_x < -1.0f) {
        pan_x = -1.0f;
    } else if (pan_x > 1.0f) {
        pan_x = 1.0f;
    }
    if (pan_y < -1.0f) {
        pan_y = -1.0f;
    } else if (pan_y > 1.0f) {
        pan_y = 1.0f;
    }
    uint32_t min_dim = (image->width < image->height) ? image->width : image->height;
    uint32_t side = (uint32_t)((float)min_dim / zoom);
    if (side < 1u) {
        side = 1u;
    }
    if (side > min_dim) {
        side = min_dim;
    }
    uint32_t max_x = image->width - side;
    uint32_t max_y = image->height - side;
    uint32_t x0 = (uint32_t)((float)max_x * 0.5f * (1.0f + pan_x));
    uint32_t y0 = (uint32_t)((float)max_y * 0.5f * (1.0f + pan_y));
    if (x0 > max_x) {
        x0 = max_x;
    }
    if (y0 > max_y) {
        y0 = max_y;
    }
    size_t src_pitch = (size_t)image->width * 4u;
    // out_px <= MEDIA_MAX_THUMB_SIDE: no overflow.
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

static ErrCode avatar_scale_square(const MediaImage *image, uint32_t out_px, MediaImage *out) {
    return avatar_scale_square_region(image, 1.0f, 0.0f, 0.0f, out_px, out);
}

// Sniff and probe before decoding: only images, and only within the side
// limit, ever reach a pixel buffer.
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

ErrCode media_avatar_crop_region(ByteSlice source, size_t max_bytes, uint32_t max_side, float zoom, float pan_x,
                                 float pan_y, uint32_t out_px, MediaImage *out_square) {
    if (out_square == NULL || out_px == 0 || out_px > MEDIA_MAX_THUMB_SIDE) {
        return ERR_INVALID_ARG;
    }
    *out_square = (MediaImage){0};
    ErrCode err = avatar_check_source(source, max_bytes, max_side);
    if (err != ERR_OK) {
        return err;
    }
    MediaImage decoded = {0};
    err = media_decode_thumbnail(source, MEDIA_MAX_THUMB_SIDE, &decoded);
    if (err == ERR_OK) {
        err = avatar_scale_square_region(&decoded, zoom, pan_x, pan_y, out_px, out_square);
    }
    media_image_free(&decoded);
    return err;
}

ErrCode media_avatar_crop(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t out_px,
                          MediaImage *out_square) {
    return media_avatar_crop_region(source, max_bytes, max_side, 1.0f, 0.0f, 0.0f, out_px, out_square);
}

static ErrCode avatar_rendition(const MediaImage *square, uint32_t px, uint8_t **out_bytes, size_t *out_len) {
    MediaImage scaled = {0};
    ErrCode err = avatar_scale_square(square, px, &scaled);
    if (err == ERR_OK) {
        err = media_encode_png(&scaled, out_bytes, out_len);
    }
    media_image_free(&scaled);
    if (err == ERR_OK && *out_len > AVATAR_MAX_BYTES) {
        bigbuf_free(*out_bytes);
        *out_bytes = NULL;
        *out_len = 0;
        err = ERR_TOO_LARGE;  // Cannot happen for an RGBA PNG of this size.
    }
    return err;
}

ErrCode media_avatar_normalize(ByteSlice source, AvatarRenditions *out) {
    if (out == NULL) {
        return ERR_INVALID_ARG;
    }
    *out = (AvatarRenditions){0};
    MediaImage square = {0};
    ErrCode err = media_avatar_crop(source, AVATAR_MAX_SOURCE_BYTES, AVATAR_MAX_SOURCE_SIDE, AVATAR_LARGE_PX,
                                    &square);
    if (err == ERR_OK) {
        err = avatar_rendition(&square, AVATAR_LARGE_PX, &out->large, &out->large_len);
    }
    if (err == ERR_OK) {
        err = avatar_rendition(&square, AVATAR_SMALL_PX, &out->small, &out->small_len);
    }
    media_image_free(&square);
    if (err != ERR_OK) {
        media_avatar_renditions_free(out);
    }
    return err;
}

void media_avatar_renditions_free(AvatarRenditions *renditions) {
    if (renditions == NULL) {
        return;
    }
    bigbuf_free(renditions->large);
    bigbuf_free(renditions->small);
    *renditions = (AvatarRenditions){0};
}

void media_image_mask_circle(MediaImage *image) {
    if (image == NULL || image->pixels == NULL || image->width != image->height || image->width == 0) {
        return;
    }
    float radius = (float)image->width / 2.0f;
    for (uint32_t y = 0; y < image->height; y++) {
        for (uint32_t x = 0; x < image->width; x++) {
            // Distance from the pixel centre to the circle centre.
            float dx = (float)x + 0.5f - radius;
            float dy = (float)y + 0.5f - radius;
            float coverage = radius - sqrtf(dx * dx + dy * dy) + 0.5f;  // 1 inside, 0 outside.
            if (coverage >= 1.0f) {
                continue;
            }
            uint8_t *alpha = &image->pixels[((size_t)y * image->width + x) * 4u + 3u];
            float kept = (coverage > 0.0f) ? coverage : 0.0f;
            *alpha = (uint8_t)((float)*alpha * kept);
        }
    }
}
