#ifndef CLACK_PLATFORM_PLAT_PATHS_H
#define CLACK_PLATFORM_PLAT_PATHS_H

// Per-user application directories (Part 17).
//
//   data   macOS   ~/Library/Application Support/<app>/
//          Linux   $XDG_DATA_HOME/<app>/   (default ~/.local/share/<app>/)
//          Windows %APPDATA%\<app>\ (backslash separators)
//   config macOS   ~/Library/Application Support/<app>/
//          Linux   $XDG_CONFIG_HOME/<app>/ (default ~/.config/<app>/)
//          Windows %APPDATA%\<app>\ (backslash separators)
//
// These match SDL_GetPrefPath's layout, so data from earlier releases is
// found where it was. The resolver is pure (environment passed in) so the
// rules are tested for every OS on any OS.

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

// The variables the rules read. NULL or "" means unset.
typedef struct {
    const char *home;             // HOME (POSIX)
    const char *xdg_data_home;    // XDG_DATA_HOME (Linux)
    const char *xdg_config_home;  // XDG_CONFIG_HOME (Linux)
    const char *appdata;          // APPDATA (Windows, roaming profile)
} PlatEnv;

#define PLAT_PATH_MAX_BYTES 1024u

PlatOs plat_current_os(void);
PlatEnv plat_env_from_process(void);

// Writes the directory, ending with the OS's separator. `app` is a relative
// name such as "clack/clack" ('/' becomes '\' on Windows) and must not
// contain "..", a drive or a leading separator. ERR_NOT_FOUND when the
// variables the OS needs are missing or not absolute (XDG paths that are
// relative are ignored, as the XDG spec requires).
ErrCode plat_resolve_dir(PlatOs os, PlatDirKind kind, const PlatEnv *env, const char *app, char *out, size_t cap);

// plat_resolve_dir for this process, then creates the directory (and its
// parents); the last component is made owner-only (0700) on POSIX.
ErrCode plat_user_dir(PlatDirKind kind, const char *app, char *out, size_t cap);

// mkdir -p for an absolute path ending with a separator. Directories it
// creates are 0700; existing ones keep their permissions.
ErrCode plat_make_dirs(const char *path);

#endif
