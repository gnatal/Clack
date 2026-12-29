#include "platform/plat_reload.h"

ErrCode plat_reload_identity(const char *path, char *out, size_t cap) {
    (void)path;
    (void)out;
    (void)cap;
    return ERR_UNAVAILABLE;
}

ErrCode plat_reload_listen(const char *name, PlatReloadFn reload_fn, void *userdata, PlatReload **out_reload) {
    (void)name;
    (void)reload_fn;
    (void)userdata;
    if (out_reload != NULL) {
        *out_reload = NULL;
    }
    return ERR_UNAVAILABLE;
}

void plat_reload_close(PlatReload **reload) {
    (void)reload;
}

ErrCode plat_reload_signal(const char *name) {
    (void)name;
    return ERR_UNAVAILABLE;
}
