#ifndef CLACK_PLATFORM_PLAT_TOAST_H
#define CLACK_PLATFORM_PLAT_TOAST_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define PLAT_TOAST_XML_BYTES 2560u

typedef struct PlatToast PlatToast;

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
} PlatToastTarget;

typedef void (*PlatToastClickFn)(void *userdata, PlatToastTarget target);

ErrCode plat_toast_create(PlatToastClickFn click_fn, void *userdata, PlatToast **out_toast);
void plat_toast_destroy(PlatToast **toast);
ErrCode plat_toast_show(PlatToast *toast, const char *title, const char *body, PlatToastTarget target);

ErrCode plat_toast_xml(const char *title, const char *body, char *out, size_t cap);

#endif
