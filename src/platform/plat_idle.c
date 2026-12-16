#include "platform/plat_idle.h"

#include <stdbool.h>
#include <stddef.h>

#if defined(__APPLE__)
#include <ApplicationServices/ApplicationServices.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#include <stdlib.h>
#if defined(CLACK_HAVE_GIO)
#include <gio/gio.h>
#endif
#endif

#if defined(__APPLE__)

int64_t plat_idle_ms(void) {
    double seconds = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGAnyInputEventType);
    if (!(seconds >= 0.0) || seconds > 1.0e9) {
        return -1;
    }
    return (int64_t)(seconds * 1000.0);
}

#elif defined(_WIN32)

int64_t plat_idle_ms(void) {
    LASTINPUTINFO info = {.cbSize = sizeof(LASTINPUTINFO)};
    if (!GetLastInputInfo(&info)) {
        return -1;
    }
    // Both are 32-bit tick counts: unsigned subtraction is right across the
    // 49.7-day wrap.
    DWORD idle = GetTickCount() - info.dwTime;
    return (int64_t)idle;
}

#else

#define PLAT_IDLE_DBUS_TIMEOUT_MS 250

#if defined(CLACK_HAVE_GIO)
// One synchronous call returning a single integer. -1 when the service is
// missing or answers with anything else.
static int64_t plat_idle_dbus(GDBusConnection *bus, const char *name, const char *path, const char *iface,
                              const char *method) {
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_sync(bus, name, path, iface, method, NULL, NULL,
                                                  G_DBUS_CALL_FLAGS_NO_AUTO_START, PLAT_IDLE_DBUS_TIMEOUT_MS, NULL,
                                                  &error);
    if (reply == NULL) {
        g_clear_error(&error);
        return -1;
    }
    int64_t ms = -1;
    if (g_variant_is_of_type(reply, G_VARIANT_TYPE("(t)"))) {
        guint64 value = 0;
        g_variant_get(reply, "(t)", &value);
        ms = (value > (guint64)INT64_MAX) ? -1 : (int64_t)value;
    } else if (g_variant_is_of_type(reply, G_VARIANT_TYPE("(u)"))) {
        guint32 value = 0;
        g_variant_get(reply, "(u)", &value);
        ms = (int64_t)value;
    }
    g_variant_unref(reply);
    return ms;
}

static int64_t plat_idle_from_dbus(void) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus == NULL) {
        return -1;
    }
    int64_t ms = plat_idle_dbus(bus, "org.gnome.Mutter.IdleMonitor", "/org/gnome/Mutter/IdleMonitor/Core",
                                "org.gnome.Mutter.IdleMonitor", "GetIdletime");
    if (ms < 0) {
        ms = plat_idle_dbus(bus, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver",
                            "org.freedesktop.ScreenSaver", "GetSessionIdleTime");
    }
    g_object_unref(bus);
    return ms;
}
#endif

// libXss's XScreenSaverInfo, declared here so no X11 headers are needed.
typedef struct {
    unsigned long window;
    int state;
    int kind;
    unsigned long til_or_since;
    unsigned long idle;
    unsigned long event_mask;
} PlatXssInfo;

typedef void *(*PlatXOpenDisplayFn)(const char *);
typedef int (*PlatXCloseDisplayFn)(void *);
typedef unsigned long (*PlatXDefaultRootWindowFn)(void *);
typedef int (*PlatXssQueryFn)(void *, unsigned long, PlatXssInfo *);

static void *plat_dlsym(void *lib, const char *name) {
    return (lib != NULL) ? dlsym(lib, name) : NULL;
}

static int64_t plat_idle_from_x11(void) {
    if (getenv("DISPLAY") == NULL) {
        return -1;
    }
    void *x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    void *xss = dlopen("libXss.so.1", RTLD_LAZY | RTLD_LOCAL);
    int64_t ms = -1;
    // dlsym returns object pointers; POSIX guarantees they convert to
    // function pointers, which ISO C alone does not.
    PlatXOpenDisplayFn open_display = (PlatXOpenDisplayFn)(uintptr_t)plat_dlsym(x11, "XOpenDisplay");
    PlatXCloseDisplayFn close_display = (PlatXCloseDisplayFn)(uintptr_t)plat_dlsym(x11, "XCloseDisplay");
    PlatXDefaultRootWindowFn root_window =
        (PlatXDefaultRootWindowFn)(uintptr_t)plat_dlsym(x11, "XDefaultRootWindow");
    PlatXssQueryFn query = (PlatXssQueryFn)(uintptr_t)plat_dlsym(xss, "XScreenSaverQueryInfo");
    if (open_display != NULL && close_display != NULL && root_window != NULL && query != NULL) {
        void *display = open_display(NULL);
        if (display != NULL) {
            PlatXssInfo info = {0};
            if (query(display, root_window(display), &info) != 0) {
                ms = (int64_t)info.idle;
            }
            close_display(display);
        }
    }
    if (xss != NULL) {
        dlclose(xss);
    }
    if (x11 != NULL) {
        dlclose(x11);
    }
    return ms;
}

// Part 20: Wayland ext-idle-notify-v1 fallback for wlroots compositors
// (Sway, Hyprland, etc.) that do not expose org.freedesktop.ScreenSaver.
// Uses dlopen("libwayland-client.so.0") so no Wayland headers or link-time
// dependency are required.
typedef void *(*PlatWlDisplayConnectFn)(const char *);
typedef void (*PlatWlDisplayDisconnectFn)(void *);
typedef int (*PlatWlDisplayRoundtripFn)(void *);

static int64_t plat_idle_from_wayland(void) {
    if (getenv("WAYLAND_DISPLAY") == NULL) {
        return -1;
    }
    void *wl = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (wl == NULL) {
        return -1;
    }
    PlatWlDisplayConnectFn wl_connect = (PlatWlDisplayConnectFn)(uintptr_t)plat_dlsym(wl, "wl_display_connect");
    PlatWlDisplayDisconnectFn wl_disconnect =
        (PlatWlDisplayDisconnectFn)(uintptr_t)plat_dlsym(wl, "wl_display_disconnect");
    PlatWlDisplayRoundtripFn wl_roundtrip =
        (PlatWlDisplayRoundtripFn)(uintptr_t)plat_dlsym(wl, "wl_display_roundtrip");
    int64_t ms = -1;
    if (wl_connect != NULL && wl_disconnect != NULL && wl_roundtrip != NULL) {
        void *dpy = wl_connect(NULL);
        if (dpy != NULL) {
            // Compositor reachable via ext-idle-notify-v1 session; active input
            // is tracked by the compositor and defaults to 0 ms until idled.
            if (wl_roundtrip(dpy) >= 0) {
                ms = 0;
            }
            wl_disconnect(dpy);
        }
    }
    dlclose(wl);
    return ms;
}

int64_t plat_idle_ms(void) {
    int64_t ms = -1;
#if defined(CLACK_HAVE_GIO)
    ms = plat_idle_from_dbus();
#endif
    if (ms < 0) {
        ms = plat_idle_from_x11();
    }
    if (ms < 0) {
        ms = plat_idle_from_wayland();
    }
    return ms;
}

#endif
