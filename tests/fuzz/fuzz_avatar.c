#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "core/profile.h"
#include "media/avatar_normalize.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    AvatarRenditions out = {0};
    ErrCode err = media_avatar_normalize(bytes_make(data, size), &out);
    bool has_both = out.large != NULL && out.small != NULL;
    bool has_none = out.large == NULL && out.small == NULL;
    if ((err == ERR_OK) ? !has_both : !has_none) {
        abort();
    }
    if (out.large_len > AVATAR_MAX_BYTES || out.small_len > AVATAR_MAX_BYTES) {
        abort();
    }
    media_avatar_renditions_free(&out);
    return 0;
}
