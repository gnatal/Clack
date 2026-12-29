#include "platform/plat_idle_wayland.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "platform/plat_dl.h"
#include "platform/plat_net.h"

#define WL_DISPLAY_SYNC                   0u
#define WL_DISPLAY_GET_REGISTRY           1u
#define WL_REGISTRY_BIND                  0u
#define IDLE_NOTIFIER_GET_NOTIFICATION    1u
#define IDLE_NOTIFIER_GET_INPUT_IDLE      2u
#define IDLE_NOTIFIER_INPUT_IDLE_VERSION  2u
#define WL_SEAT_BIND_VERSION              1u

typedef struct WlProxy WlProxy;
typedef struct WlInterface WlInterface;

typedef struct {
    const char *name;
    const char *signature;
    const WlInterface **types;
} WlMessage;

struct WlInterface {
    const char *name;
    int version;
    int method_count;
    const WlMessage *methods;
    int event_count;
    const WlMessage *events;
};

typedef struct {
    void (*global)(void *data, WlProxy *registry, uint32_t name, const char *interface, uint32_t version);
    void (*global_remove)(void *data, WlProxy *registry, uint32_t name);
} WlRegistryListener;

typedef struct {
    void (*done)(void *data, WlProxy *callback, uint32_t serial);
} WlCallbackListener;

typedef struct {
    void (*idled)(void *data, WlProxy *notification);
    void (*resumed)(void *data, WlProxy *notification);
} IdleNotificationListener;

typedef WlProxy *(*WlConnectFn)(const char *name);
typedef void (*WlDisplayFn)(WlProxy *display);
typedef int (*WlDisplayIntFn)(WlProxy *display);
typedef WlProxy *(*WlConstructorFn)(WlProxy *proxy, uint32_t opcode, const WlInterface *interface,
                                    uint32_t version, ...);
typedef int (*WlAddListenerFn)(WlProxy *proxy, void (**implementation)(void), void *data);
typedef void (*WlProxyDestroyFn)(WlProxy *proxy);

typedef struct {
    WlConnectFn connect;
    WlDisplayFn disconnect;
    WlDisplayIntFn get_fd;
    WlDisplayIntFn flush;
    WlDisplayIntFn prepare_read;
    WlDisplayFn cancel_read;
    WlDisplayIntFn read_events;
    WlDisplayIntFn dispatch_pending;
    WlConstructorFn construct;
    WlAddListenerFn add_listener;
    WlProxyDestroyFn proxy_destroy;
    const WlInterface *registry_interface;
    const WlInterface *callback_interface;
    const WlInterface *seat_interface;
} WlApi;

struct PlatIdleWayland {
    pthread_t thread;
    int wake_read_fd;
    int wake_write_fd;
    uint32_t threshold_ms;
    atomic_bool should_stop;
    atomic_bool is_watching;
    _Atomic int64_t idle_since_ms;
    PlatLib *lib;
    WlApi api;
    WlProxy *display;
    WlProxy *registry;
    WlProxy *sync;
    WlProxy *seat;
    WlProxy *notifier;
    WlProxy *notification;
    uint32_t notifier_version;
    bool is_unsupported;
};

static const WlMessage k_notification_requests[] = {{"destroy", "", NULL}};
static const WlMessage k_notification_events[] = {{"idled", "", NULL}, {"resumed", "", NULL}};
static const WlInterface k_notification_interface = {
    "ext_idle_notification_v1", 2, 1, k_notification_requests, 2, k_notification_events,
};

static const WlInterface *k_get_notification_types[] = {&k_notification_interface, NULL, NULL};
static const WlMessage k_notifier_requests[] = {
    {"destroy", "", NULL},
    {"get_idle_notification", "nuo", k_get_notification_types},
    {"get_input_idle_notification", "2nuo", k_get_notification_types},
};
static const WlInterface k_notifier_interface = {"ext_idle_notifier_v1", 2, 3, k_notifier_requests, 0, NULL};

static int64_t idle_wl_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static const WlInterface *idle_wl_interface_sym(PlatLib *lib, const char *name) {
    PlatDlFn symbol = plat_dl_sym(lib, name);
    const WlInterface *interface = NULL;
    memcpy(&interface, &symbol, sizeof(interface));
    return interface;
}

static bool idle_wl_load(PlatIdleWayland *m) {
    if (plat_dl_open("libwayland-client.so.0", &m->lib) != ERR_OK) {
        return false;
    }
    PlatLib *lib = m->lib;
    WlApi *api = &m->api;
    api->connect = (WlConnectFn)plat_dl_sym(lib, "wl_display_connect");
    api->disconnect = (WlDisplayFn)plat_dl_sym(lib, "wl_display_disconnect");
    api->get_fd = (WlDisplayIntFn)plat_dl_sym(lib, "wl_display_get_fd");
    api->flush = (WlDisplayIntFn)plat_dl_sym(lib, "wl_display_flush");
    api->prepare_read = (WlDisplayIntFn)plat_dl_sym(lib, "wl_display_prepare_read");
    api->cancel_read = (WlDisplayFn)plat_dl_sym(lib, "wl_display_cancel_read");
    api->read_events = (WlDisplayIntFn)plat_dl_sym(lib, "wl_display_read_events");
    api->dispatch_pending = (WlDisplayIntFn)plat_dl_sym(lib, "wl_display_dispatch_pending");
    api->construct = (WlConstructorFn)plat_dl_sym(lib, "wl_proxy_marshal_constructor_versioned");
    api->add_listener = (WlAddListenerFn)plat_dl_sym(lib, "wl_proxy_add_listener");
    api->proxy_destroy = (WlProxyDestroyFn)plat_dl_sym(lib, "wl_proxy_destroy");
    api->registry_interface = idle_wl_interface_sym(lib, "wl_registry_interface");
    api->callback_interface = idle_wl_interface_sym(lib, "wl_callback_interface");
    api->seat_interface = idle_wl_interface_sym(lib, "wl_seat_interface");
    bool has_display_calls = api->connect != NULL && api->disconnect != NULL && api->get_fd != NULL &&
                             api->flush != NULL && api->prepare_read != NULL && api->cancel_read != NULL &&
                             api->read_events != NULL && api->dispatch_pending != NULL;
    bool has_proxy_calls = api->construct != NULL && api->add_listener != NULL && api->proxy_destroy != NULL;
    return has_display_calls && has_proxy_calls && api->registry_interface != NULL &&
           api->callback_interface != NULL && api->seat_interface != NULL;
}

static void idle_wl_on_idled(void *data, WlProxy *notification) {
    (void)notification;
    PlatIdleWayland *m = data;
    atomic_store(&m->idle_since_ms, idle_wl_now_ms() - (int64_t)m->threshold_ms);
}

static void idle_wl_on_resumed(void *data, WlProxy *notification) {
    (void)notification;
    PlatIdleWayland *m = data;
    atomic_store(&m->idle_since_ms, 0);
}

static IdleNotificationListener k_notification_listener = {idle_wl_on_idled, idle_wl_on_resumed};

static WlProxy *idle_wl_bind(PlatIdleWayland *m, uint32_t name, const WlInterface *interface, uint32_t version) {
    return m->api.construct(m->registry, WL_REGISTRY_BIND, interface, version, name, interface->name, version,
                            (void *)NULL);
}

static void idle_wl_on_global(void *data, WlProxy *registry, uint32_t name, const char *interface,
                              uint32_t version) {
    (void)registry;
    PlatIdleWayland *m = data;
    if (m->seat == NULL && strcmp(interface, "wl_seat") == 0) {
        m->seat = idle_wl_bind(m, name, m->api.seat_interface, WL_SEAT_BIND_VERSION);
    } else if (m->notifier == NULL && strcmp(interface, k_notifier_interface.name) == 0) {
        m->notifier_version = (version < IDLE_NOTIFIER_INPUT_IDLE_VERSION) ? 1u : IDLE_NOTIFIER_INPUT_IDLE_VERSION;
        m->notifier = idle_wl_bind(m, name, &k_notifier_interface, m->notifier_version);
    }
}

static void idle_wl_on_global_remove(void *data, WlProxy *registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static WlRegistryListener k_registry_listener = {idle_wl_on_global, idle_wl_on_global_remove};

static void idle_wl_on_globals_listed(void *data, WlProxy *callback, uint32_t serial) {
    (void)callback;
    (void)serial;
    PlatIdleWayland *m = data;
    m->is_unsupported = true;
    if (m->seat == NULL || m->notifier == NULL) {
        return;
    }
    uint32_t opcode = (m->notifier_version >= IDLE_NOTIFIER_INPUT_IDLE_VERSION) ? IDLE_NOTIFIER_GET_INPUT_IDLE
                                                                                : IDLE_NOTIFIER_GET_NOTIFICATION;
    m->notification = m->api.construct(m->notifier, opcode, &k_notification_interface, m->notifier_version,
                                       (void *)NULL, m->threshold_ms, m->seat);
    if (m->notification == NULL ||
        m->api.add_listener(m->notification, (void (**)(void))&k_notification_listener, m) != 0) {
        return;
    }
    m->is_unsupported = false;
    atomic_store(&m->is_watching, true);
}

static WlCallbackListener k_sync_listener = {idle_wl_on_globals_listed};

static bool idle_wl_connect(PlatIdleWayland *m) {
    m->display = m->api.connect(NULL);
    if (m->display == NULL) {
        return false;
    }
    m->registry = m->api.construct(m->display, WL_DISPLAY_GET_REGISTRY, m->api.registry_interface, 1u,
                                   (void *)NULL);
    if (m->registry == NULL ||
        m->api.add_listener(m->registry, (void (**)(void))&k_registry_listener, m) != 0) {
        return false;
    }
    m->sync = m->api.construct(m->display, WL_DISPLAY_SYNC, m->api.callback_interface, 1u, (void *)NULL);
    return m->sync != NULL && m->api.add_listener(m->sync, (void (**)(void))&k_sync_listener, m) == 0;
}

static bool idle_wl_wait_events(PlatIdleWayland *m) {
    while (m->api.prepare_read(m->display) != 0) {
        if (m->api.dispatch_pending(m->display) < 0) {
            return false;
        }
    }
    (void)m->api.flush(m->display);
    PlatPollFd fds[2] = {
        plat_pollfd(m->api.get_fd(m->display), POLLIN),
        plat_pollfd(m->wake_read_fd, POLLIN),
    };
    int ready = plat_poll(fds, 2, -1);
    if (ready <= 0 || fds[0].revents == 0) {
        m->api.cancel_read(m->display);
        return ready > 0 || errno == EINTR;
    }
    return m->api.read_events(m->display) >= 0 && m->api.dispatch_pending(m->display) >= 0;
}

static void idle_wl_disconnect(PlatIdleWayland *m) {
    WlProxy **proxies[] = {&m->notification, &m->notifier, &m->seat, &m->sync, &m->registry};
    for (size_t i = 0; i < sizeof(proxies) / sizeof(proxies[0]); i++) {
        if (*proxies[i] != NULL) {
            m->api.proxy_destroy(*proxies[i]);
            *proxies[i] = NULL;
        }
    }
    if (m->display != NULL) {
        m->api.disconnect(m->display);
        m->display = NULL;
    }
    plat_dl_close(&m->lib);
}

static void *idle_wl_thread(void *userdata) {
    PlatIdleWayland *m = userdata;
    bool is_running = idle_wl_load(m) && idle_wl_connect(m);
    while (is_running && !m->is_unsupported && !atomic_load(&m->should_stop)) {
        is_running = idle_wl_wait_events(m);
    }
    if (!atomic_load(&m->should_stop)) {
        LOG_INFO("wayland idle time: %s", m->is_unsupported ? "not offered by this compositor" : "connection lost");
    }
    atomic_store(&m->is_watching, false);
    idle_wl_disconnect(m);
    return NULL;
}

ErrCode plat_idle_wayland_start(uint32_t threshold_ms, PlatIdleWayland **out_monitor) {
    if (threshold_ms == 0 || out_monitor == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_monitor = NULL;
    const char *display_name = getenv("WAYLAND_DISPLAY");
    if (display_name == NULL || display_name[0] == '\0') {
        return ERR_UNAVAILABLE;
    }
    PlatIdleWayland *m = calloc(1, sizeof(*m));
    if (m == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    m->threshold_ms = threshold_ms;
    ErrCode err = plat_wake_open(&m->wake_read_fd, &m->wake_write_fd);
    if (err == ERR_OK && pthread_create(&m->thread, NULL, idle_wl_thread, m) != 0) {
        err = ERR_THREAD;
    }
    if (err != ERR_OK) {
        plat_wake_close(&m->wake_read_fd, &m->wake_write_fd);
        free(m);
        return err;
    }
    *out_monitor = m;
    return ERR_OK;
}

void plat_idle_wayland_stop(PlatIdleWayland **monitor) {
    if (monitor == NULL || *monitor == NULL) {
        return;
    }
    PlatIdleWayland *m = *monitor;
    atomic_store(&m->should_stop, true);
    plat_wake_signal(m->wake_write_fd);
    pthread_join(m->thread, NULL);
    plat_wake_close(&m->wake_read_fd, &m->wake_write_fd);
    free(m);
    *monitor = NULL;
}

int64_t plat_idle_wayland_ms(const PlatIdleWayland *monitor) {
    if (monitor == NULL || !atomic_load(&monitor->is_watching)) {
        return -1;
    }
    int64_t since = atomic_load(&monitor->idle_since_ms);
    if (since == 0) {
        return 0;
    }
    int64_t idle = idle_wl_now_ms() - since;
    return (idle > 0) ? idle : 0;
}
