#ifndef CLACK_MEDIA_AVATAR_NORMALIZE_H
#define CLACK_MEDIA_AVATAR_NORMALIZE_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

typedef struct {
    uint8_t *large;
    size_t large_len;
    uint8_t *small;
    size_t small_len;
} AvatarRenditions;

ErrCode media_avatar_normalize(ByteSlice source, AvatarRenditions *out);
void media_avatar_renditions_free(AvatarRenditions *renditions);

#endif
