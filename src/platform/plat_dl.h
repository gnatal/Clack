#ifndef CLACK_PLATFORM_PLAT_DL_H
#define CLACK_PLATFORM_PLAT_DL_H

#include <stddef.h>

#include "core/err.h"

typedef struct PlatLib PlatLib;

ErrCode plat_dl_open(const char *path_utf8, PlatLib **out_lib);
void plat_dl_close(PlatLib **lib);

typedef void (*PlatDlFn)(void);
PlatDlFn plat_dl_sym(PlatLib *lib, const char *name);

ErrCode plat_dl_exe_dir(char *out, size_t out_size);

#endif
