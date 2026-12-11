#include "platform/plat_paths.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/plat_fs.h"

PlatOs plat_current_os(void) {
#if defined(_WIN32)
    return PLAT_OS_WINDOWS;
#elif defined(__APPLE__)
    return PLAT_OS_MACOS;
#else
    return PLAT_OS_LINUX;
#endif
}

PlatEnv plat_env_from_process(void) {
    PlatEnv env = {
        .home = getenv("HOME"),
        .xdg_data_home = getenv("XDG_DATA_HOME"),
        .xdg_config_home = getenv("XDG_CONFIG_HOME"),
        .appdata = getenv("APPDATA"),
    };
    return env;
}

static bool plat_is_set(const char *value) {
    return value != NULL && value[0] != '\0';
}

static bool plat_is_absolute(PlatOs os, const char *path) {
    if (os == PLAT_OS_WINDOWS) {
        bool has_drive = ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
                         path[1] == ':' && (path[2] == '\\' || path[2] == '/');
        bool is_unc = path[0] == '\\' && path[1] == '\\';
        return has_drive || is_unc;
    }
    return path[0] == '/';
}

// A relative app name made of plain components: no "..", no "." and no
// separators at either end, so it can never climb out of the base.
static bool plat_app_is_valid(const char *app) {
    size_t len = strlen(app);
    if (len == 0 || app[0] == '/' || app[0] == '\\' || app[len - 1] == '/' || strchr(app, ':') != NULL ||
        strchr(app, '\\') != NULL) {
        return false;
    }
    const char *part = app;
    while (*part != '\0') {
        const char *end = strchr(part, '/');
        size_t n = (end == NULL) ? strlen(part) : (size_t)(end - part);
        bool is_dots = (n == 1 && part[0] == '.') || (n == 2 && part[0] == '.' && part[1] == '.');
        if (n == 0 || is_dots) {
            return false;
        }
        part += n;
        if (*part == '/') {
            part++;
        }
    }
    return true;
}

// Picks the base directory and the suffix appended to it.
static bool plat_pick_base(PlatOs os, PlatDirKind kind, const PlatEnv *env, const char **base, const char **suffix) {
    *suffix = "";
    switch (os) {
    case PLAT_OS_WINDOWS:
        *base = env->appdata;
        return plat_is_set(*base) && plat_is_absolute(os, *base);
    case PLAT_OS_MACOS:
        *base = env->home;
        *suffix = "/Library/Application Support";
        return plat_is_set(*base) && plat_is_absolute(os, *base);
    case PLAT_OS_LINUX: {
        const char *xdg = (kind == PLAT_DIR_DATA) ? env->xdg_data_home : env->xdg_config_home;
        if (plat_is_set(xdg) && plat_is_absolute(os, xdg)) {
            *base = xdg;
            return true;
        }
        *base = env->home;
        *suffix = (kind == PLAT_DIR_DATA) ? "/.local/share" : "/.config";
        return plat_is_set(*base) && plat_is_absolute(os, *base);
    }
    }
    return false;
}

ErrCode plat_resolve_dir(PlatOs os, PlatDirKind kind, const PlatEnv *env, const char *app, char *out, size_t cap) {
    if (env == NULL || app == NULL || out == NULL || cap == 0 || !plat_app_is_valid(app)) {
        return ERR_INVALID_ARG;
    }
    out[0] = '\0';
    const char *base = NULL;
    const char *suffix = NULL;
    if (!plat_pick_base(os, kind, env, &base, &suffix)) {
        return ERR_NOT_FOUND;
    }
    char sep = (os == PLAT_OS_WINDOWS) ? '\\' : '/';
    size_t base_len = strlen(base);
    while (base_len > 1 && (base[base_len - 1] == '/' || base[base_len - 1] == '\\')) {
        base_len--;  // "/home/me/" and "/home/me" give the same answer.
    }
    if (base_len > (size_t)INT32_MAX) {
        return ERR_BUFFER_TOO_SMALL;
    }
    int n = snprintf(out, cap, "%.*s%s%c%s%c", (int)base_len, base, suffix, sep, app, sep);
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    for (int i = 0; i < n && os == PLAT_OS_WINDOWS; i++) {
        if (out[i] == '/') {
            out[i] = '\\';
        }
    }
    return ERR_OK;
}

ErrCode plat_make_dirs(const char *dir) {
    char path[PLAT_PATH_MAX_BYTES];
    size_t len = (dir != NULL) ? strlen(dir) : 0;
    if (len == 0 || len >= sizeof(path)) {
        return ERR_INVALID_ARG;
    }
    memcpy(path, dir, len + 1u);
    // A UNC path (\\server\share\..., e.g. a redirected %APPDATA%) starts
    // creating after the share: "\\server" is not a directory.
    size_t first = 1;
    if (len > 2 && path[0] == '\\' && path[1] == '\\') {
        size_t seps = 0;
        for (first = 2; first < len && seps < 2; first++) {
            seps += (path[first] == '\\' || path[first] == '/') ? 1u : 0u;
        }
    }
    for (size_t i = first; i < len; i++) {
        bool is_sep = path[i] == '/' || path[i] == '\\';
        if (!is_sep || path[i - 1] == ':') {
            continue;  // "C:\" is a drive root, not a directory to create.
        }
        char saved = path[i];
        path[i] = '\0';
        bool is_dir = plat_mkdir_private(path) == 0 || plat_path_exists(path);  // EEXIST is fine.
        path[i] = saved;
        if (!is_dir) {
            return ERR_IO;
        }
    }
    return ERR_OK;
}

ErrCode plat_user_dir(PlatDirKind kind, const char *app, char *out, size_t cap) {
    PlatEnv env = plat_env_from_process();
    ErrCode err = plat_resolve_dir(plat_current_os(), kind, &env, app, out, cap);
    if (err != ERR_OK) {
        return err;
    }
    err = plat_make_dirs(out);
    if (err == ERR_OK) {
        plat_chmod_private_dir(out);
    }
    return err;
}
