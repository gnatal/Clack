#include "platform/plat_url_scheme.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/plat_fs.h"
#include "platform/plat_paths.h"
#include "platform/plat_proc.h"

#if defined(_WIN32)
#include <windows.h>
#elif !defined(__APPLE__)
#include <unistd.h>
#endif

#define URL_EXE_PATH_BYTES 1024u
#define URL_EXEC_BYTES     2304u

// ===========================================================================
// Pure helpers
// ===========================================================================

static bool url_append(char *out, size_t cap, size_t *n, const char *text) {
    size_t len = strlen(text);
    if (*n + len >= cap) {
        return false;
    }
    memcpy(&out[*n], text, len);
    *n += len;
    out[*n] = '\0';
    return true;
}

// The desktop-entry spec applies two layers: the quoting rule (a backslash
// before each of: double quote, backtick, dollar, backslash, inside double
// quotes), then the string escape that doubles every backslash. '%' introduces field codes, so a literal one is "%%".
static const char *url_desktop_escape(char c) {
    switch (c) {
    case '"':  return "\\\\\"";
    case '`':  return "\\\\`";
    case '$':  return "\\\\$";
    case '\\': return "\\\\\\\\";
    case '%':  return "%%";
    default:   return NULL;
    }
}

ErrCode plat_desktop_exec_line(const char *exe, char *out, size_t cap) {
    if (exe == NULL || exe[0] != '/' || out == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    out[0] = '\0';
    size_t n = 0;
    bool is_ok = url_append(out, cap, &n, "\"");
    for (size_t i = 0; exe[i] != '\0' && is_ok; i++) {
        unsigned char c = (unsigned char)exe[i];
        if (c < 0x20u || c == 0x7Fu) {
            out[0] = '\0';
            return ERR_INVALID_ARG;  // A newline would start a new key.
        }
        const char *escaped = url_desktop_escape((char)c);
        char plain[2] = {(char)c, '\0'};
        is_ok = url_append(out, cap, &n, (escaped != NULL) ? escaped : plain);
    }
    is_ok = is_ok && url_append(out, cap, &n, "\" " PLAT_URL_HANDLER_FLAG " %u");
    if (!is_ok) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    return ERR_OK;
}

ErrCode plat_windows_url_command(const char *exe, char *out, size_t cap) {
    if (exe == NULL || exe[0] == '\0' || strchr(exe, '"') != NULL || out == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    int n = snprintf(out, cap, "\"%s\" " PLAT_URL_HANDLER_FLAG " \"%%1\"", exe);
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    return ERR_OK;
}

// ===========================================================================
// Windows: HKCU\Software\Classes\clack
// ===========================================================================

#if defined(_WIN32)

static bool url_reg_set(HKEY root, const wchar_t *subkey, const wchar_t *name, const wchar_t *value) {
    HKEY key = NULL;
    if (RegCreateKeyExW(root, subkey, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS) {
        return false;
    }
    DWORD bytes = (DWORD)((wcslen(value) + 1u) * sizeof(wchar_t));
    LSTATUS rc = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, bytes);
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

ErrCode plat_url_scheme_register(void) {
    wchar_t wexe[URL_EXE_PATH_BYTES];
    DWORD len = GetModuleFileNameW(NULL, wexe, URL_EXE_PATH_BYTES);
    if (len == 0 || len >= URL_EXE_PATH_BYTES) {
        return ERR_IO;
    }
    char exe[URL_EXE_PATH_BYTES * 3u];
    if (WideCharToMultiByte(CP_UTF8, 0, wexe, -1, exe, (int)sizeof(exe), NULL, NULL) <= 0) {
        return ERR_IO;
    }
    char command[URL_EXEC_BYTES * 2u];
    ErrCode err = plat_windows_url_command(exe, command, sizeof(command));
    if (err != ERR_OK) {
        return err;
    }
    wchar_t wcommand[URL_EXEC_BYTES * 2u];
    wchar_t wicon[URL_EXE_PATH_BYTES + 8u];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, command, -1, wcommand, (int)(URL_EXEC_BYTES * 2u)) <= 0 ||
        swprintf(wicon, URL_EXE_PATH_BYTES + 8u, L"\"%ls\",0", wexe) < 0) {
        return ERR_IO;
    }
    bool is_ok = url_reg_set(HKEY_CURRENT_USER, L"Software\\Classes\\clack", NULL, L"URL:Clack link") &&
                 url_reg_set(HKEY_CURRENT_USER, L"Software\\Classes\\clack", L"URL Protocol", L"") &&
                 url_reg_set(HKEY_CURRENT_USER, L"Software\\Classes\\clack\\DefaultIcon", NULL, wicon) &&
                 url_reg_set(HKEY_CURRENT_USER, L"Software\\Classes\\clack\\shell\\open\\command", NULL, wcommand);
    return is_ok ? ERR_OK : ERR_IO;
}

// ===========================================================================
// macOS: the bundle declares the scheme
// ===========================================================================

#elif defined(__APPLE__)

ErrCode plat_url_scheme_register(void) {
    return ERR_UNAVAILABLE;
}

// ===========================================================================
// Linux and other freedesktop systems
// ===========================================================================

#else

// The program to register: the AppImage file when running from one (its
// mount point changes every launch), else this executable.
static bool url_exe_path(char *out, size_t cap) {
    const char *appimage = getenv("APPIMAGE");
    if (appimage != NULL && appimage[0] == '/' && strlen(appimage) < cap) {
        memcpy(out, appimage, strlen(appimage) + 1u);
        return true;
    }
    ssize_t n = readlink("/proc/self/exe", out, cap - 1u);
    if (n <= 0 || (size_t)n >= cap - 1u) {
        return false;
    }
    out[n] = '\0';
    return true;
}

static ErrCode url_write_desktop_file(const char *dir, const char *exec_line) {
    char path[PLAT_PATH_MAX_BYTES];
    char tmp[PLAT_PATH_MAX_BYTES];
    int n1 = snprintf(path, sizeof(path), "%sclack.desktop", dir);
    int n2 = snprintf(tmp, sizeof(tmp), "%s.clack.desktop.tmp", dir);
    if (n1 <= 0 || (size_t)n1 >= sizeof(path) || n2 <= 0 || (size_t)n2 >= sizeof(tmp)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    FILE *f = plat_fopen(tmp, "w");
    if (f == NULL) {
        return ERR_IO;
    }
    int rc = fprintf(f,
                     "[Desktop Entry]\n"
                     "Type=Application\n"
                     "Name=Clack\n"
                     "GenericName=Chat\n"
                     "Comment=Lightweight native chat client\n"
                     "Exec=%s\n"
                     "Icon=clack\n"
                     "Terminal=false\n"
                     "Categories=Network;Chat;InstantMessaging;\n"
                     "MimeType=x-scheme-handler/clack;\n"
                     "StartupNotify=true\n",
                     exec_line);
    bool is_ok = rc > 0 && fflush(f) == 0;
    is_ok = (fclose(f) == 0) && is_ok;
    if (!is_ok || plat_rename(tmp, path) != 0) {
        plat_unlink(tmp);
        return ERR_IO;
    }
    return ERR_OK;
}

// Runs a helper to completion; a missing helper is not an error.
static int url_run(const char *const argv[]) {
    PlatChild child = {0};
    if (plat_spawn(argv, &child) != ERR_OK) {
        return -1;
    }
    return plat_child_wait(&child);
}

ErrCode plat_url_scheme_register(void) {
    char exe[URL_EXE_PATH_BYTES];
    char exec_line[URL_EXEC_BYTES];
    char dir[PLAT_PATH_MAX_BYTES];
    if (!url_exe_path(exe, sizeof(exe))) {
        return ERR_IO;
    }
    ErrCode err = plat_desktop_exec_line(exe, exec_line, sizeof(exec_line));
    if (err != ERR_OK) {
        return err;
    }
    PlatEnv env = plat_env_from_process();
    err = plat_resolve_dir(PLAT_OS_LINUX, PLAT_DIR_DATA, &env, "applications", dir, sizeof(dir));
    if (err == ERR_OK) {
        err = plat_make_dirs(dir);
    }
    if (err == ERR_OK) {
        err = url_write_desktop_file(dir, exec_line);
    }
    if (err != ERR_OK) {
        return err;
    }
    const char *update_argv[] = {"update-desktop-database", dir, NULL};
    (void)url_run(update_argv);  // Optional: refreshes the MIME cache sooner.
    const char *mime_argv[] = {"xdg-mime", "default", "clack.desktop", "x-scheme-handler/clack", NULL};
    return (url_run(mime_argv) == 0) ? ERR_OK : ERR_UNAVAILABLE;
}

#endif
