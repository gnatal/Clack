#ifndef CLACK_CORE_AVATAR_CROP_H
#define CLACK_CORE_AVATAR_CROP_H

#include <stdint.h>

#define AVATAR_CROP_MIN_ZOOM 1.0f
#define AVATAR_CROP_MAX_ZOOM 4.0f

typedef struct {
    float zoom;
    float pan_x;
    float pan_y;
} AvatarCrop;

typedef struct {
    float x;
    float y;
    float side;
} AvatarCropRect;

AvatarCrop avatar_crop_centered(void);
AvatarCrop avatar_crop_clamp(AvatarCrop crop);
AvatarCropRect avatar_crop_rect(AvatarCrop crop, uint32_t width, uint32_t height);

AvatarCrop avatar_crop_pan_by(AvatarCrop crop, uint32_t width, uint32_t height, float dx, float dy);
AvatarCrop avatar_crop_zoom_to(AvatarCrop crop, uint32_t width, uint32_t height, float zoom);

float avatar_crop_zoom_fraction(AvatarCrop crop);
float avatar_crop_zoom_at_fraction(float fraction);

#endif
