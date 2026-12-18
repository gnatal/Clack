#ifndef CLACK_MEDIA_AVATAR_H
#define CLACK_MEDIA_AVATAR_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "media/decode.h"

typedef struct {
    uint8_t *large;
    size_t large_len;
    uint8_t *small;
    size_t small_len;
} AvatarRenditions;

ErrCode media_avatar_crop(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t out_px,
                          MediaImage *out_square);

ErrCode media_avatar_crop_region(ByteSlice source, size_t max_bytes, uint32_t max_side, float zoom, float pan_x,
                                 float pan_y, uint32_t out_px, MediaImage *out_square);

ErrCode media_avatar_normalize(ByteSlice source, AvatarRenditions *out);
void media_avatar_renditions_free(AvatarRenditions *renditions);

ErrCode media_encode_png(const MediaImage *image, uint8_t **out_bytes, size_t *out_len);

void media_image_mask_circle(MediaImage *image);

#endif
