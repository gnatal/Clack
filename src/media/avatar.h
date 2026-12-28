#ifndef CLACK_MEDIA_AVATAR_H
#define CLACK_MEDIA_AVATAR_H

#include <stddef.h>
#include <stdint.h>

#include "core/avatar_crop.h"
#include "core/err.h"
#include "core/str.h"
#include "media/decode.h"

ErrCode media_avatar_crop(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t out_px,
                          MediaImage *out_square);

ErrCode media_avatar_crop_region(ByteSlice source, size_t max_bytes, uint32_t max_side, AvatarCrop crop,
                                 uint32_t out_px, MediaImage *out_square);

ErrCode media_avatar_decode(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t preview_side,
                            MediaImage *out_image);

ErrCode media_encode_png(const MediaImage *image, uint8_t **out_bytes, size_t *out_len);

void media_image_mask_circle(MediaImage *image);

#endif
