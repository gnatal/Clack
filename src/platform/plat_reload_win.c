#include "platform/plat_reload.h"

#include <windows.h>
#include <sddl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "platform/plat_acl_win.h"

#define RELOAD_PATH_CHARS 1024
#define RELOAD_NAME_CHARS 128
#define RELOAD_SDDL_CHARS 256

struct PlatReload {
    HANDLE reload_event;
    HANDLE stop_event;
    HANDLE thread;
    PlatReloadFn reload_fn;
    void *userdata;
};

ErrCode plat_reload_identity(const char *path, char *out, size_t cap) {
    if (path == NULL || path[0] == '\0' || out == NULL || cap == 0 || cap > INT_MAX) {
        return ERR_INVALID_ARG;
    }
    wchar_t wide[RELOAD_PATH_CHARS];
    wchar_t full[RELOAD_PATH_CHARS];
    wchar_t folded[RELOAD_PATH_CHARS];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, RELOAD_PATH_CHARS) <= 0) {
        return ERR_INVALID_ARG;
    }
    DWORD len = GetFullPathNameW(wide, RELOAD_PATH_CHARS, full, NULL);
    if (len == 0 || len >= RELOAD_PATH_CHARS) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, full, -1, folded, RELOAD_PATH_CHARS, NULL, NULL, 0) <= 0 ||
        WideCharToMultiByte(CP_UTF8, 0, folded, -1, out, (int)cap, NULL, NULL) <= 0) {
        return ERR_BUFFER_TOO_SMALL;
    }
    return ERR_OK;
}

static bool reload_event_name(const char *name, wchar_t out[RELOAD_NAME_CHARS]) {
    if (name == NULL || name[0] == '\0' || strchr(name, '\\') != NULL) {
        return false;
    }
    char full[RELOAD_NAME_CHARS];
    int n = snprintf(full, sizeof(full), "Global\\ClackServerReload-%s", name);
    return n > 0 && (size_t)n < sizeof(full) &&
           MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, full, -1, out, RELOAD_NAME_CHARS) > 0;
}

static HANDLE reload_create_event(const wchar_t *name) {
    PlatWinSid user = {0};
    LPWSTR user_text = NULL;
    if (!plat_win_current_user(&user) || !ConvertSidToStringSidW(&user.sid, &user_text)) {
        return NULL;
    }
    wchar_t sddl[RELOAD_SDDL_CHARS];
    int n = swprintf(sddl, RELOAD_SDDL_CHARS, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;%ls)", user_text);
    LocalFree(user_text);
    PSECURITY_DESCRIPTOR descriptor = NULL;
    if (n <= 0 || !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &descriptor, NULL)) {
        return NULL;
    }
    SECURITY_ATTRIBUTES attributes = {.nLength = sizeof(attributes), .lpSecurityDescriptor = descriptor};
    HANDLE event = CreateEventW(&attributes, FALSE, FALSE, name);
    LocalFree(descriptor);
    return event;
}

static DWORD WINAPI reload_loop(LPVOID param) {
    const PlatReload *reload = param;
    HANDLE handles[2] = {reload->stop_event, reload->reload_event};
    while (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1u) {
        reload->reload_fn(reload->userdata);
    }
    return 0;
}

ErrCode plat_reload_listen(const char *name, PlatReloadFn reload_fn, void *userdata, PlatReload **out_reload) {
    wchar_t event_name[RELOAD_NAME_CHARS];
    if (reload_fn == NULL || out_reload == NULL || !reload_event_name(name, event_name)) {
        return ERR_INVALID_ARG;
    }
    *out_reload = NULL;
    PlatReload *reload = calloc(1, sizeof(*reload));
    if (reload == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    reload->reload_fn = reload_fn;
    reload->userdata = userdata;
    reload->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    reload->reload_event = reload_create_event(event_name);
    if (reload->stop_event != NULL && reload->reload_event != NULL) {
        reload->thread = CreateThread(NULL, 0, reload_loop, reload, 0, NULL);
    }
    if (reload->thread == NULL) {
        LOG_WARN("cannot listen for --reload (Windows error %lu)", GetLastError());
        plat_reload_close(&reload);
        return ERR_IO;
    }
    *out_reload = reload;
    return ERR_OK;
}

void plat_reload_close(PlatReload **reload) {
    if (reload == NULL || *reload == NULL) {
        return;
    }
    PlatReload *r = *reload;
    if (r->thread != NULL) {
        SetEvent(r->stop_event);
        WaitForSingleObject(r->thread, INFINITE);
        CloseHandle(r->thread);
    }
    if (r->reload_event != NULL) {
        CloseHandle(r->reload_event);
    }
    if (r->stop_event != NULL) {
        CloseHandle(r->stop_event);
    }
    free(r);
    *reload = NULL;
}

ErrCode plat_reload_signal(const char *name) {
    wchar_t event_name[RELOAD_NAME_CHARS];
    if (!reload_event_name(name, event_name)) {
        return ERR_INVALID_ARG;
    }
    HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, event_name);
    if (event == NULL) {
        return (GetLastError() == ERROR_ACCESS_DENIED) ? ERR_FORBIDDEN : ERR_NOT_FOUND;
    }
    bool is_ok = SetEvent(event);
    CloseHandle(event);
    return is_ok ? ERR_OK : ERR_IO;
}
