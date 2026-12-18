#ifndef CLACK_PLATFORM_PLAT_PATHS_H
#define CLACK_PLATFORM_PLAT_PATHS_H

#include <stddef.h>

#include "core/err.h"

typedef enum {
    PLAT_OS_MACOS,
    PLAT_OS_LINUX,
    PLAT_OS_WINDOWS,
} PlatOs;

typedef enum {
    PLAT_DIR_DATA,
    PLAT_DIR_CONFIG,
} PlatDirKind;

typedef struct {
    const char *home;
    const char *xdg_data_home;
    const char *xdg_config_home;
    const char *appdata;
} PlatEnv;

#define PLAT_PATH_MAX_BYTES 1024u

PlatOs plat_current_os(void);
PlatEnv plat_env_from_process(void);

ErrCode plat_resolve_dir(PlatOs os, PlatDirKind kind, const PlatEnv *env, const char *app, char *out, size_t cap);

ErrCode plat_user_dir(PlatDirKind kind, const char *app, char *out, size_t cap);

ErrCode plat_make_dirs(const char *path);

#endif
