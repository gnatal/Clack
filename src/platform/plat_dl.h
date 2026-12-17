#ifndef CLACK_PLATFORM_PLAT_DL_H
#define CLACK_PLATFORM_PLAT_DL_H

// Runtime library loading (Part 22: FFmpeg is loaded on first media use
// instead of at process start). dlopen/dlsym on POSIX, LoadLibraryW /
// GetProcAddress on Windows.
//
// Security: callers pass only names or paths fixed at build time (never
// anything from the network or a file), so no remote input chooses what
// code is loaded.

#include <stddef.h>

#include "core/err.h"

typedef struct PlatLib PlatLib;

// Loads `path_utf8` (a bare file name uses the OS search order). The
// handle stays loaded for the whole run unless plat_dl_close is called.
// ERR_NOT_FOUND when the library cannot be loaded.
ErrCode plat_dl_open(const char *path_utf8, PlatLib **out_lib);
void plat_dl_close(PlatLib **lib);

// The address of exported symbol `name`, or NULL. Returned as a generic
// function pointer: ISO C forbids converting a data pointer (dlsym's
// void *) to a function pointer, so the one conversion happens here.
typedef void (*PlatDlFn)(void);
PlatDlFn plat_dl_sym(PlatLib *lib, const char *name);

// The directory holding the running executable (no trailing separator),
// for libraries bundled next to it (Clack.app/Contents/libs, the AppImage,
// the Windows install folder). ERR_UNAVAILABLE when it cannot be found.
ErrCode plat_dl_exe_dir(char *out, size_t out_size);

#endif
