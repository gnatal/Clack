#ifndef CLACK_PLATFORM_PLAT_RELOAD_H
#define CLACK_PLATFORM_PLAT_RELOAD_H

#include <stddef.h>

#include "core/err.h"

typedef struct PlatReload PlatReload;
typedef void (*PlatReloadFn)(void *userdata);

ErrCode plat_reload_identity(const char *path, char *out, size_t cap);
ErrCode plat_reload_listen(const char *name, PlatReloadFn reload_fn, void *userdata, PlatReload **out_reload);
void plat_reload_close(PlatReload **reload);
ErrCode plat_reload_signal(const char *name);

#endif
