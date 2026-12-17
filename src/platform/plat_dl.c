#include "platform/plat_dl.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#define PLAT_DL_PATH_CHARS 1024u

struct PlatLib {
#if defined(_WIN32)
    HMODULE module;
#else
    void *handle;
#endif
};

#if defined(_WIN32)
static void *plat_dl_load(const char *path_utf8) {
    wchar_t wide[PLAT_DL_PATH_CHARS] = {0};
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path_utf8, -1, wide, (int)PLAT_DL_PATH_CHARS) <= 0) {
        return NULL;
    }
    // LOAD_LIBRARY_SEARCH_DEFAULT_DIRS keeps the current directory out of
    // the search order (DLL planting); the application folder is included.
    DWORD flags = LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    if (wcschr(wide, L'\\') != NULL || wcschr(wide, L'/') != NULL) {
        flags |= LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR;
    }
    return (void *)LoadLibraryExW(wide, NULL, flags);
}
#else
static void *plat_dl_load(const char *path_utf8) {
    // RTLD_LOCAL: FFmpeg's symbols do not leak into later dlsym(RTLD_DEFAULT).
    return dlopen(path_utf8, RTLD_NOW | RTLD_LOCAL);
}
#endif

ErrCode plat_dl_open(const char *path_utf8, PlatLib **out_lib) {
    if (path_utf8 == NULL || path_utf8[0] == '\0' || out_lib == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_lib = NULL;
    void *native = plat_dl_load(path_utf8);
    if (native == NULL) {
        return ERR_NOT_FOUND;
    }
    PlatLib *lib = calloc(1, sizeof(*lib));
    if (lib == NULL) {
#if defined(_WIN32)
        FreeLibrary((HMODULE)native);
#else
        dlclose(native);
#endif
        return ERR_OUT_OF_MEMORY;
    }
#if defined(_WIN32)
    lib->module = (HMODULE)native;
#else
    lib->handle = native;
#endif
    *out_lib = lib;
    return ERR_OK;
}

void plat_dl_close(PlatLib **lib) {
    if (lib == NULL || *lib == NULL) {
        return;
    }
#if defined(_WIN32)
    FreeLibrary((*lib)->module);
#else
    dlclose((*lib)->handle);
#endif
    free(*lib);
    *lib = NULL;
}

PlatDlFn plat_dl_sym(PlatLib *lib, const char *name) {
    if (lib == NULL || name == NULL) {
        return NULL;
    }
    PlatDlFn fn = NULL;
#if defined(_WIN32)
    FARPROC proc = GetProcAddress(lib->module, name);
    // FARPROC and PlatDlFn are both function pointers: same representation.
    memcpy(&fn, &proc, sizeof(fn));
#else
    void *addr = dlsym(lib->handle, name);
    // POSIX guarantees dlsym's result converts to a function pointer; ISO C
    // does not allow the cast, so copy the representation instead.
    _Static_assert(sizeof(addr) == sizeof(fn), "function and data pointers differ in size");
    memcpy(&fn, &addr, sizeof(fn));
#endif
    return fn;
}

static ErrCode plat_dl_strip_file(char *path, size_t len) {
    while (len > 0) {
        len--;
        if (path[len] == '/' || path[len] == '\\') {
            path[len] = '\0';
            return ERR_OK;
        }
    }
    return ERR_UNAVAILABLE;
}

ErrCode plat_dl_exe_dir(char *out, size_t out_size) {
    if (out == NULL || out_size < 2u) {
        return ERR_INVALID_ARG;
    }
    out[0] = '\0';
#if defined(_WIN32)
    wchar_t wide[PLAT_DL_PATH_CHARS] = {0};
    DWORD n = GetModuleFileNameW(NULL, wide, PLAT_DL_PATH_CHARS);
    if (n == 0 || n >= PLAT_DL_PATH_CHARS) {
        return ERR_UNAVAILABLE;
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)out_size, NULL, NULL);
    if (bytes <= 0) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
#elif defined(__APPLE__)
    uint32_t size = (uint32_t)(out_size > UINT32_MAX ? UINT32_MAX : out_size);
    if (_NSGetExecutablePath(out, &size) != 0) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
#elif defined(__linux__)
    ssize_t n = readlink("/proc/self/exe", out, out_size - 1u);
    if (n <= 0) {
        return ERR_UNAVAILABLE;
    }
    out[n] = '\0';
#else
    return ERR_UNAVAILABLE;
#endif
    return plat_dl_strip_file(out, strlen(out));
}
