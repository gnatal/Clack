#ifndef CLACK_MEDIA_VIDEO_BLUR_H
#define CLACK_MEDIA_VIDEO_BLUR_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define VIDEO_BLUR_DEFAULT_RADIUS 6u
#define VIDEO_BLUR_MAX_RADIUS     16u

ErrCode video_blur_i420(uint8_t *i420, uint32_t width, uint32_t height, uint8_t radius,
                        uint8_t *scratch, size_t scratch_cap);

#endif
