#include "platform/plat_a11y.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/plat_dl.h"

#define DBUS_BUS_SESSION            0
#define DBUS_TYPE_BOOLEAN           ((int)'b')
#define DBUS_TYPE_INT32             ((int)'i')
#define DBUS_TYPE_UINT32            ((int)'u')
#define DBUS_TYPE_STRING            ((int)'s')
#define DBUS_TYPE_OBJECT_PATH       ((int)'o')
#define DBUS_TYPE_ARRAY             ((int)'a')
#define DBUS_TYPE_STRUCT            ((int)'r')
#define DBUS_TYPE_VARIANT           ((int)'v')
#define DBUS_HANDLER_RESULT_HANDLED 0
#define DBUS_HANDLER_RESULT_NOT_YET 1

#define ATSPI_ROLE_PUSH_BUTTON      43u
#define ATSPI_ROLE_PAGE_TAB         36u
#define ATSPI_ROLE_TEXT             60u
#define ATSPI_ROLE_LABEL            28u
#define ATSPI_ROLE_APPLICATION      75u

#define ATSPI_STATE_ENABLED         7u
#define ATSPI_STATE_FOCUSABLE       10u
#define ATSPI_STATE_FOCUSED         11u
#define ATSPI_STATE_SENSITIVE       23u
#define ATSPI_STATE_SHOWING         24u
#define ATSPI_STATE_VISIBLE         28u

#define ATSPI_ROOT_PATH             "/org/a11y/atspi/accessible/root"
#define ATSPI_NODE_PREFIX           "/org/a11y/atspi/accessible/node_"
#define ATSPI_IFACE_ACCESSIBLE      "org.a11y.atspi.Accessible"
#define ATSPI_IFACE_COMPONENT       "org.a11y.atspi.Component"
#define ATSPI_IFACE_ACTION          "org.a11y.atspi.Action"
#define ATSPI_IFACE_PROPS           "org.freedesktop.DBus.Properties"

typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;

typedef struct {
    const char *name;
    const char *message;
    unsigned int dummy1 : 1;
    unsigned int dummy2 : 1;
    unsigned int dummy3 : 1;
    unsigned int dummy4 : 1;
    unsigned int dummy5 : 1;
    void *padding1;
} DBusError;

typedef struct {
    void *dummy1;
    void *dummy2;
    uint32_t dummy3;
    int dummy4;
    int dummy5;
    int dummy6;
    int dummy7;
    int dummy8;
    int dummy9;
    int dummy10;
    int dummy11;
    int pad1;
    void *pad2;
    void *pad3;
} DBusMessageIter;

typedef int (*DBusObjectPathMessageFn)(DBusConnection *, DBusMessage *, void *);

typedef struct {
    void (*unregister_function)(DBusConnection *, void *);
    DBusObjectPathMessageFn message_function;
    void (*pad1)(void *);
    void (*pad2)(void *);
    void (*pad3)(void *);
    void (*pad4)(void *);
} DBusObjectPathVTable;

typedef void (*DbusErrorInitFn)(DBusError *);
typedef void (*DbusErrorFreeFn)(DBusError *);
typedef int (*DbusErrorIsSetFn)(const DBusError *);
typedef DBusConnection *(*DbusBusGetFn)(int, DBusError *);
typedef DBusConnection *(*DbusConnectionOpenFn)(const char *, DBusError *);
typedef int (*DbusBusRegisterFn)(DBusConnection *, DBusError *);
typedef const char *(*DbusBusGetUniqueNameFn)(DBusConnection *);
typedef void (*DbusConnectionUnrefFn)(DBusConnection *);
typedef int (*DbusConnectionSendFn)(DBusConnection *, DBusMessage *, uint32_t *);
typedef DBusMessage *(*DbusConnectionSendReplyFn)(DBusConnection *, DBusMessage *, int, DBusError *);
typedef int (*DbusConnectionDispatchFn)(DBusConnection *, int);
typedef int (*DbusConnectionRegFallbackFn)(DBusConnection *, const char *, const DBusObjectPathVTable *, void *);
typedef int (*DbusConnectionUnregFn)(DBusConnection *, const char *);
typedef DBusMessage *(*DbusMsgNewCallFn)(const char *, const char *, const char *, const char *);
typedef DBusMessage *(*DbusMsgNewReturnFn)(DBusMessage *);
typedef DBusMessage *(*DbusMsgNewSignalFn)(const char *, const char *, const char *);
typedef void (*DbusMsgUnrefFn)(DBusMessage *);
typedef const char *(*DbusMsgGetStrFn)(DBusMessage *);
typedef int (*DbusMsgIsCallFn)(DBusMessage *, const char *, const char *);
typedef int (*DbusMsgIterInitFn)(DBusMessage *, DBusMessageIter *);
typedef void (*DbusMsgIterAppendInitFn)(DBusMessage *, DBusMessageIter *);
typedef int (*DbusMsgIterGetArgTypeFn)(DBusMessageIter *);
typedef void (*DbusMsgIterGetBasicFn)(DBusMessageIter *, void *);
typedef int (*DbusMsgIterNextFn)(DBusMessageIter *);
typedef void (*DbusMsgIterRecurseFn)(DBusMessageIter *, DBusMessageIter *);
typedef int (*DbusMsgIterAppendBasicFn)(DBusMessageIter *, int, const void *);
typedef int (*DbusMsgIterOpenContainerFn)(DBusMessageIter *, int, const char *, DBusMessageIter *);
typedef int (*DbusMsgIterCloseContainerFn)(DBusMessageIter *, DBusMessageIter *);

typedef struct {
    bool tried;
    bool loaded;
    PlatLib *lib;
    DbusErrorInitFn error_init;
    DbusErrorFreeFn error_free;
    DbusErrorIsSetFn error_is_set;
    DbusBusGetFn bus_get;
    DbusConnectionOpenFn conn_open;
    DbusBusRegisterFn bus_register;
    DbusBusGetUniqueNameFn bus_unique_name;
    DbusConnectionUnrefFn conn_unref;
    DbusConnectionSendFn conn_send;
    DbusConnectionSendReplyFn conn_send_reply;
    DbusConnectionDispatchFn conn_dispatch;
    DbusConnectionRegFallbackFn conn_reg_fallback;
    DbusConnectionUnregFn conn_unreg;
    DbusMsgNewCallFn msg_new_call;
    DbusMsgNewReturnFn msg_new_return;
    DbusMsgNewSignalFn msg_new_signal;
    DbusMsgUnrefFn msg_unref;
    DbusMsgGetStrFn msg_get_path;
    DbusMsgIsCallFn msg_is_call;
    DbusMsgIterInitFn iter_init;
    DbusMsgIterAppendInitFn iter_append_init;
    DbusMsgIterGetArgTypeFn iter_arg_type;
    DbusMsgIterGetBasicFn iter_get_basic;
    DbusMsgIterNextFn iter_next;
    DbusMsgIterRecurseFn iter_recurse;
    DbusMsgIterAppendBasicFn iter_append_basic;
    DbusMsgIterOpenContainerFn iter_open_container;
    DbusMsgIterCloseContainerFn iter_close_container;
} DbusApi;

typedef struct {
    PlatA11yRole role;
    char *label;
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
    bool is_focused;
} AtspiNode;

typedef struct {
    DBusConnection *bus;
    void *window;
    char unique_name[128];
    AtspiNode *nodes;
    size_t count;
    bool registered;
} AtspiState;

static DbusApi g_dbus = {0};
static AtspiState g_atspi = {0};
static atomic_long g_pending_press = -1;

static bool dbus_sym(const char *name, void *out_fn) {
    PlatDlFn fn = plat_dl_sym(g_dbus.lib, name);
    if (fn == NULL) {
        return false;
    }
    memcpy(out_fn, &fn, sizeof(fn));
    return true;
}

static bool dbus_load(void) {
    if (g_dbus.tried) {
        return g_dbus.loaded;
    }
    g_dbus.tried = true;
    if (plat_dl_open("libdbus-1.so.3", &g_dbus.lib) != ERR_OK) {
        return false;
    }
    bool ok = dbus_sym("dbus_error_init", &g_dbus.error_init) &&
              dbus_sym("dbus_error_free", &g_dbus.error_free) &&
              dbus_sym("dbus_error_is_set", &g_dbus.error_is_set) &&
              dbus_sym("dbus_bus_get", &g_dbus.bus_get) &&
              dbus_sym("dbus_connection_open", &g_dbus.conn_open) &&
              dbus_sym("dbus_bus_register", &g_dbus.bus_register) &&
              dbus_sym("dbus_bus_get_unique_name", &g_dbus.bus_unique_name) &&
              dbus_sym("dbus_connection_unref", &g_dbus.conn_unref) &&
              dbus_sym("dbus_connection_send", &g_dbus.conn_send) &&
              dbus_sym("dbus_connection_send_with_reply_and_block", &g_dbus.conn_send_reply) &&
              dbus_sym("dbus_connection_read_write_dispatch", &g_dbus.conn_dispatch) &&
              dbus_sym("dbus_connection_register_fallback", &g_dbus.conn_reg_fallback) &&
              dbus_sym("dbus_connection_unregister_object_path", &g_dbus.conn_unreg) &&
              dbus_sym("dbus_message_new_method_call", &g_dbus.msg_new_call) &&
              dbus_sym("dbus_message_new_method_return", &g_dbus.msg_new_return) &&
              dbus_sym("dbus_message_new_signal", &g_dbus.msg_new_signal) &&
              dbus_sym("dbus_message_unref", &g_dbus.msg_unref) &&
              dbus_sym("dbus_message_get_path", &g_dbus.msg_get_path) &&
              dbus_sym("dbus_message_is_method_call", &g_dbus.msg_is_call) &&
              dbus_sym("dbus_message_iter_init", &g_dbus.iter_init) &&
              dbus_sym("dbus_message_iter_init_append", &g_dbus.iter_append_init) &&
              dbus_sym("dbus_message_iter_get_arg_type", &g_dbus.iter_arg_type) &&
              dbus_sym("dbus_message_iter_get_basic", &g_dbus.iter_get_basic) &&
              dbus_sym("dbus_message_iter_next", &g_dbus.iter_next) &&
              dbus_sym("dbus_message_iter_recurse", &g_dbus.iter_recurse) &&
              dbus_sym("dbus_message_iter_append_basic", &g_dbus.iter_append_basic) &&
              dbus_sym("dbus_message_iter_open_container", &g_dbus.iter_open_container) &&
              dbus_sym("dbus_message_iter_close_container", &g_dbus.iter_close_container);
    if (!ok) {
        plat_dl_close(&g_dbus.lib);
        return false;
    }
    g_dbus.loaded = true;
    return true;
}

static uint32_t atspi_role(PlatA11yRole role) {
    switch (role) {
    case PLAT_A11Y_BUTTON:      return ATSPI_ROLE_PUSH_BUTTON;
    case PLAT_A11Y_TAB:         return ATSPI_ROLE_PAGE_TAB;
    case PLAT_A11Y_TEXT_FIELD:  return ATSPI_ROLE_TEXT;
    case PLAT_A11Y_STATIC_TEXT: return ATSPI_ROLE_LABEL;
    }
    return ATSPI_ROLE_LABEL;
}

static bool atspi_parse_node_path(const char *path, size_t *out_index) {
    size_t prefix_len = strlen(ATSPI_NODE_PREFIX);
    if (path == NULL || strncmp(path, ATSPI_NODE_PREFIX, prefix_len) != 0) {
        return false;
    }
    char *end = NULL;
    unsigned long idx = strtoul(path + prefix_len, &end, 10);
    if (end == path + prefix_len || *end != '\0' || idx >= g_atspi.count) {
        return false;
    }
    *out_index = (size_t)idx;
    return true;
}

static void atspi_append_ref(DBusMessageIter *it, const char *bus_name, const char *path) {
    DBusMessageIter st;
    g_dbus.iter_open_container(it, DBUS_TYPE_STRUCT, NULL, &st);
    g_dbus.iter_append_basic(&st, DBUS_TYPE_STRING, &bus_name);
    g_dbus.iter_append_basic(&st, DBUS_TYPE_OBJECT_PATH, &path);
    g_dbus.iter_close_container(it, &st);
}

static int atspi_handle_message(DBusConnection *conn, DBusMessage *msg, void *userdata) {
    (void)userdata;
    const char *path = g_dbus.msg_get_path(msg);
    if (path == NULL) {
        return DBUS_HANDLER_RESULT_NOT_YET;
    }
    bool is_root = strcmp(path, ATSPI_ROOT_PATH) == 0;
    size_t index = 0;
    if (!is_root && !atspi_parse_node_path(path, &index)) {
        return DBUS_HANDLER_RESULT_NOT_YET;
    }
    DBusMessage *reply = g_dbus.msg_new_return(msg);
    if (reply == NULL) {
        return DBUS_HANDLER_RESULT_NOT_YET;
    }
    DBusMessageIter it;
    g_dbus.iter_append_init(reply, &it);
    bool handled = false;
    if (g_dbus.msg_is_call(msg, ATSPI_IFACE_ACCESSIBLE, "GetRole")) {
        uint32_t role = is_root ? ATSPI_ROLE_APPLICATION : atspi_role(g_atspi.nodes[index].role);
        g_dbus.iter_append_basic(&it, DBUS_TYPE_UINT32, &role);
        handled = true;
    } else if (g_dbus.msg_is_call(msg, ATSPI_IFACE_ACCESSIBLE, "GetChildAtIndex")) {
        DBusMessageIter arg;
        int32_t req = -1;
        if (g_dbus.iter_init(msg, &arg) && g_dbus.iter_arg_type(&arg) == DBUS_TYPE_INT32) {
            g_dbus.iter_get_basic(&arg, &req);
        }
        char child_path[64] = "/org/a11y/atspi/null";
        if (is_root && req >= 0 && (size_t)req < g_atspi.count) {
            snprintf(child_path, sizeof(child_path), "%s%d", ATSPI_NODE_PREFIX, req);
        }
        atspi_append_ref(&it, g_atspi.unique_name, child_path);
        handled = true;
    } else if (g_dbus.msg_is_call(msg, ATSPI_IFACE_ACCESSIBLE, "GetState")) {
        DBusMessageIter arr;
        g_dbus.iter_open_container(&it, DBUS_TYPE_ARRAY, "u", &arr);
        uint32_t mask = (1u << ATSPI_STATE_ENABLED) | (1u << ATSPI_STATE_SENSITIVE) |
                        (1u << ATSPI_STATE_SHOWING) | (1u << ATSPI_STATE_VISIBLE);
        if (!is_root && g_atspi.nodes[index].role != PLAT_A11Y_STATIC_TEXT) {
            mask |= (1u << ATSPI_STATE_FOCUSABLE);
            if (g_atspi.nodes[index].is_focused) {
                mask |= (1u << ATSPI_STATE_FOCUSED);
            }
        }
        uint32_t hi = 0;
        g_dbus.iter_append_basic(&arr, DBUS_TYPE_UINT32, &mask);
        g_dbus.iter_append_basic(&arr, DBUS_TYPE_UINT32, &hi);
        g_dbus.iter_close_container(&it, &arr);
        handled = true;
    } else if (g_dbus.msg_is_call(msg, ATSPI_IFACE_PROPS, "Get")) {
        DBusMessageIter arg;
        const char *iface = "";
        const char *prop = "";
        if (g_dbus.iter_init(msg, &arg) && g_dbus.iter_arg_type(&arg) == DBUS_TYPE_STRING) {
            g_dbus.iter_get_basic(&arg, &iface);
            if (g_dbus.iter_next(&arg) && g_dbus.iter_arg_type(&arg) == DBUS_TYPE_STRING) {
                g_dbus.iter_get_basic(&arg, &prop);
            }
        }
        (void)iface;
        if (strcmp(prop, "Name") == 0) {
            const char *name = is_root ? "Clack"
                                       : ((g_atspi.nodes[index].label != NULL) ? g_atspi.nodes[index].label : "");
            DBusMessageIter var;
            g_dbus.iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
            g_dbus.iter_append_basic(&var, DBUS_TYPE_STRING, &name);
            g_dbus.iter_close_container(&it, &var);
            handled = true;
        } else if (strcmp(prop, "ChildCount") == 0) {
            int32_t count = is_root ? (int32_t)g_atspi.count : 0;
            DBusMessageIter var;
            g_dbus.iter_open_container(&it, DBUS_TYPE_VARIANT, "i", &var);
            g_dbus.iter_append_basic(&var, DBUS_TYPE_INT32, &count);
            g_dbus.iter_close_container(&it, &var);
            handled = true;
        }
    } else if (!is_root && g_dbus.msg_is_call(msg, ATSPI_IFACE_COMPONENT, "GetExtents")) {
        DBusMessageIter st;
        g_dbus.iter_open_container(&it, DBUS_TYPE_STRUCT, NULL, &st);
        g_dbus.iter_append_basic(&st, DBUS_TYPE_INT32, &g_atspi.nodes[index].x);
        g_dbus.iter_append_basic(&st, DBUS_TYPE_INT32, &g_atspi.nodes[index].y);
        g_dbus.iter_append_basic(&st, DBUS_TYPE_INT32, &g_atspi.nodes[index].w);
        g_dbus.iter_append_basic(&st, DBUS_TYPE_INT32, &g_atspi.nodes[index].h);
        g_dbus.iter_close_container(&it, &st);
        handled = true;
    } else if (!is_root && g_dbus.msg_is_call(msg, ATSPI_IFACE_ACTION, "DoAction")) {
        uint32_t ok = (g_atspi.nodes[index].role != PLAT_A11Y_STATIC_TEXT) ? 1u : 0u;
        if (ok != 0) {
            atomic_store(&g_pending_press, (long)index);
        }
        g_dbus.iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &ok);
        handled = true;
    }
    if (handled) {
        g_dbus.conn_send(conn, reply, NULL);
    }
    g_dbus.msg_unref(reply);
    return handled ? DBUS_HANDLER_RESULT_HANDLED : DBUS_HANDLER_RESULT_NOT_YET;
}

static bool atspi_query_bus_address(char *out, size_t out_cap) {
    const char *env = getenv("AT_SPI_BUS_ADDRESS");
    if (env != NULL && env[0] != '\0') {
        return snprintf(out, out_cap, "%s", env) < (int)out_cap;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusConnection *session = g_dbus.bus_get(DBUS_BUS_SESSION, &err);
    if (session == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        return false;
    }
    DBusMessage *call = g_dbus.msg_new_call("org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress");
    DBusMessage *reply = (call != NULL) ? g_dbus.conn_send_reply(session, call, 250, &err) : NULL;
    if (call != NULL) {
        g_dbus.msg_unref(call);
    }
    bool ok = false;
    if (reply != NULL && !g_dbus.error_is_set(&err)) {
        DBusMessageIter it;
        const char *addr = NULL;
        if (g_dbus.iter_init(reply, &it) && g_dbus.iter_arg_type(&it) == DBUS_TYPE_STRING) {
            g_dbus.iter_get_basic(&it, &addr);
            if (addr != NULL && addr[0] != '\0') {
                ok = snprintf(out, out_cap, "%s", addr) < (int)out_cap;
            }
        }
    }
    if (reply != NULL) {
        g_dbus.msg_unref(reply);
    }
    g_dbus.error_free(&err);
    g_dbus.conn_unref(session);
    return ok;
}

static bool atspi_connect(void) {
    if (g_atspi.bus != NULL) {
        return true;
    }
    char addr[512];
    if (!atspi_query_bus_address(addr, sizeof(addr))) {
        return false;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusConnection *bus = g_dbus.conn_open(addr, &err);
    if (bus == NULL || g_dbus.error_is_set(&err) || !g_dbus.bus_register(bus, &err)) {
        if (bus != NULL) {
            g_dbus.conn_unref(bus);
        }
        g_dbus.error_free(&err);
        return false;
    }
    g_dbus.error_free(&err);
    const char *uname = g_dbus.bus_unique_name(bus);
    snprintf(g_atspi.unique_name, sizeof(g_atspi.unique_name), "%s", (uname != NULL) ? uname : "");
    static const DBusObjectPathVTable vtable = {.message_function = atspi_handle_message};
    g_dbus.conn_reg_fallback(bus, "/org/a11y/atspi/accessible", &vtable, NULL);
    g_atspi.bus = bus;
    g_atspi.registered = true;
    return true;
}

static void atspi_emit_object_signal(const char *path, const char *member, const char *detail,
                                     int32_t d1, int32_t d2, const char *text) {
    if (g_atspi.bus == NULL) {
        return;
    }
    DBusMessage *sig = g_dbus.msg_new_signal(path, "org.a11y.atspi.Event.Object", member);
    if (sig == NULL) {
        return;
    }
    DBusMessageIter it;
    DBusMessageIter var;
    g_dbus.iter_append_init(sig, &it);
    g_dbus.iter_append_basic(&it, DBUS_TYPE_STRING, &detail);
    g_dbus.iter_append_basic(&it, DBUS_TYPE_INT32, &d1);
    g_dbus.iter_append_basic(&it, DBUS_TYPE_INT32, &d2);
    g_dbus.iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
    const char *payload = (text != NULL) ? text : "";
    g_dbus.iter_append_basic(&var, DBUS_TYPE_STRING, &payload);
    g_dbus.iter_close_container(&it, &var);
    g_dbus.conn_send(g_atspi.bus, sig, NULL);
    g_dbus.msg_unref(sig);
}

static void atspi_clear_nodes(void) {
    for (size_t i = 0; i < g_atspi.count; i++) {
        free(g_atspi.nodes[i].label);
    }
    free(g_atspi.nodes);
    g_atspi.nodes = NULL;
    g_atspi.count = 0;
}

bool plat_a11y_is_supported(void) {
    return dbus_load();
}

bool plat_a11y_screen_reader_active(void) {
    if (!dbus_load()) {
        return false;
    }
    DBusError err;
    g_dbus.error_init(&err);
    DBusConnection *session = g_dbus.bus_get(DBUS_BUS_SESSION, &err);
    if (session == NULL || g_dbus.error_is_set(&err)) {
        g_dbus.error_free(&err);
        return false;
    }
    DBusMessage *call = g_dbus.msg_new_call("org.a11y.Bus", "/org/a11y/bus", ATSPI_IFACE_PROPS, "Get");
    bool active = false;
    if (call != NULL) {
        DBusMessageIter it;
        const char *iface = "org.a11y.Status";
        const char *prop = "ScreenReaderEnabled";
        g_dbus.iter_append_init(call, &it);
        g_dbus.iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
        g_dbus.iter_append_basic(&it, DBUS_TYPE_STRING, &prop);
        DBusMessage *reply = g_dbus.conn_send_reply(session, call, 150, &err);
        g_dbus.msg_unref(call);
        if (reply != NULL && !g_dbus.error_is_set(&err)) {
            DBusMessageIter ri;
            DBusMessageIter sub;
            uint32_t flag = 0;
            if (g_dbus.iter_init(reply, &ri) && g_dbus.iter_arg_type(&ri) == DBUS_TYPE_VARIANT) {
                g_dbus.iter_recurse(&ri, &sub);
                if (g_dbus.iter_arg_type(&sub) == DBUS_TYPE_BOOLEAN) {
                    g_dbus.iter_get_basic(&sub, &flag);
                    active = flag != 0;
                }
            }
        }
        if (reply != NULL) {
            g_dbus.msg_unref(reply);
        }
    }
    g_dbus.error_free(&err);
    g_dbus.conn_unref(session);
    return active;
}

ErrCode plat_a11y_publish(void *native_window, const PlatA11yNode *nodes, size_t count) {
    if (native_window == NULL || (nodes == NULL && count > 0)) {
        return ERR_INVALID_ARG;
    }
    if (!dbus_load() || !atspi_connect()) {
        return ERR_UNAVAILABLE;
    }
    g_atspi.window = native_window;
    bool resized = g_atspi.count != count;
    atspi_clear_nodes();
    if (count > 0) {
        g_atspi.nodes = calloc(count, sizeof(*g_atspi.nodes));
        if (g_atspi.nodes == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
    }
    long focused = -1;
    for (size_t i = 0; i < count; i++) {
        const char *src = (nodes[i].label != NULL) ? nodes[i].label : "";
        size_t len = strlen(src);
        char *copy = malloc(len + 1u);
        if (copy == NULL) {
            atspi_clear_nodes();
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, src, len + 1u);
        g_atspi.nodes[i] = (AtspiNode){
            .role = nodes[i].role,
            .label = copy,
            .x = (int32_t)nodes[i].x,
            .y = (int32_t)nodes[i].y,
            .w = (int32_t)nodes[i].w,
            .h = (int32_t)nodes[i].h,
            .is_focused = nodes[i].is_focused,
        };
        g_atspi.count++;
        if (nodes[i].is_focused) {
            focused = (long)i;
        }
    }
    if (focused >= 0) {
        char path[64];
        snprintf(path, sizeof(path), "%s%ld", ATSPI_NODE_PREFIX, focused);
        atspi_emit_object_signal(path, "StateChanged", "focused", 1, 0, g_atspi.nodes[focused].label);
    } else if (resized) {
        atspi_emit_object_signal(ATSPI_ROOT_PATH, "ChildrenChanged", "add", 0, (int32_t)count, "");
    }
    g_dbus.conn_dispatch(g_atspi.bus, 0);
    return ERR_OK;
}

bool plat_a11y_take_press(size_t *out_index) {
    if (g_atspi.bus != NULL) {
        g_dbus.conn_dispatch(g_atspi.bus, 0);
    }
    long index = atomic_exchange(&g_pending_press, -1);
    if (index < 0 || out_index == NULL) {
        return false;
    }
    *out_index = (size_t)index;
    return true;
}

void plat_a11y_announce(void *native_window, const char *text) {
    if (native_window == NULL || text == NULL || text[0] == '\0' || !dbus_load() || !atspi_connect()) {
        return;
    }
    atspi_emit_object_signal(ATSPI_ROOT_PATH, "Announcement", "", 1, 0, text);
    g_dbus.conn_dispatch(g_atspi.bus, 0);
}

void plat_a11y_detach(void *native_window) {
    if (g_atspi.window != NULL && native_window != NULL && g_atspi.window != native_window) {
        return;
    }
    atspi_clear_nodes();
    if (g_atspi.bus != NULL) {
        if (g_atspi.registered) {
            g_dbus.conn_unreg(g_atspi.bus, "/org/a11y/atspi/accessible");
        }
        g_dbus.conn_unref(g_atspi.bus);
        g_atspi.bus = NULL;
        g_atspi.registered = false;
    }
    g_atspi.window = NULL;
}
