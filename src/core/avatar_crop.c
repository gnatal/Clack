#include "core/avatar_crop.h"

static float avatar_crop_clamp_value(float value, float low, float high) {
    if (!(value >= low)) {
        return low;
    }
    return (value > high) ? high : value;
}

AvatarCrop avatar_crop_centered(void) {
    return (AvatarCrop){.zoom = AVATAR_CROP_MIN_ZOOM};
}

AvatarCrop avatar_crop_clamp(AvatarCrop crop) {
    crop.zoom = avatar_crop_clamp_value(crop.zoom, AVATAR_CROP_MIN_ZOOM, AVATAR_CROP_MAX_ZOOM);
    crop.pan_x = avatar_crop_clamp_value(crop.pan_x, -1.0f, 1.0f);
    crop.pan_y = avatar_crop_clamp_value(crop.pan_y, -1.0f, 1.0f);
    return crop;
}

AvatarCropRect avatar_crop_rect(AvatarCrop crop, uint32_t width, uint32_t height) {
    crop = avatar_crop_clamp(crop);
    float w = (float)width;
    float h = (float)height;
    float side = ((w < h) ? w : h) / crop.zoom;
    return (AvatarCropRect){
        .x = (w - side) * 0.5f * (1.0f + crop.pan_x),
        .y = (h - side) * 0.5f * (1.0f + crop.pan_y),
        .side = side,
    };
}

static float avatar_crop_pan_from_offset(float offset, float room) {
    if (room <= 0.0f) {
        return 0.0f;
    }
    return avatar_crop_clamp_value(2.0f * offset / room - 1.0f, -1.0f, 1.0f);
}

AvatarCrop avatar_crop_pan_by(AvatarCrop crop, uint32_t width, uint32_t height, float dx, float dy) {
    crop = avatar_crop_clamp(crop);
    AvatarCropRect rect = avatar_crop_rect(crop, width, height);
    crop.pan_x = avatar_crop_pan_from_offset(rect.x - dx * rect.side, (float)width - rect.side);
    crop.pan_y = avatar_crop_pan_from_offset(rect.y - dy * rect.side, (float)height - rect.side);
    return crop;
}

AvatarCrop avatar_crop_zoom_to(AvatarCrop crop, uint32_t width, uint32_t height, float zoom) {
    AvatarCropRect before = avatar_crop_rect(crop, width, height);
    crop.zoom = zoom;
    crop = avatar_crop_clamp(crop);
    float side = avatar_crop_rect(crop, width, height).side;
    float shift = (before.side - side) * 0.5f;
    crop.pan_x = avatar_crop_pan_from_offset(before.x + shift, (float)width - side);
    crop.pan_y = avatar_crop_pan_from_offset(before.y + shift, (float)height - side);
    return crop;
}

float avatar_crop_zoom_fraction(AvatarCrop crop) {
    crop = avatar_crop_clamp(crop);
    return (crop.zoom - AVATAR_CROP_MIN_ZOOM) / (AVATAR_CROP_MAX_ZOOM - AVATAR_CROP_MIN_ZOOM);
}

float avatar_crop_zoom_at_fraction(float fraction) {
    fraction = avatar_crop_clamp_value(fraction, 0.0f, 1.0f);
    return AVATAR_CROP_MIN_ZOOM + fraction * (AVATAR_CROP_MAX_ZOOM - AVATAR_CROP_MIN_ZOOM);
}
