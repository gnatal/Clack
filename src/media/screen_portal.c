#include "media/screen_portal.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gio/gio.h>
#include <gio/gunixfdlist.h>

#include "core/log.h"

#define PORTAL_BUS_NAME       "org.freedesktop.portal.Desktop"
#define PORTAL_PATH           "/org/freedesktop/portal/desktop"
#define PORTAL_SCREENCAST     "org.freedesktop.portal.ScreenCast"
#define PORTAL_REQUEST        "org.freedesktop.portal.Request"
#define PORTAL_SESSION        "org.freedesktop.portal.Session"
#define PORTAL_CALL_MS        10000
#define PORTAL_CURSOR_IN_FRAME 2u
#define PORTAL_PATH_BYTES     256u
#define PORTAL_TOKEN_BYTES    32u

struct ScreenPortal {
    GMainContext *context;
    GCancellable *cancellable;
    GDBusConnection *bus;
    char session_path[PORTAL_PATH_BYTES];
    guint closed_subscription;
    bool has_session;
    bool is_session_closed;
};

typedef struct {
    bool has_answer;
    uint32_t code;
    GVariant *results;
} PortalAnswer;

static atomic_uint s_next_token;

ErrCode screen_portal_create(ScreenPortal **out_portal) {
    if (out_portal == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_portal = NULL;
    ScreenPortal *portal = calloc(1u, sizeof(*portal));
    if (portal == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    portal->context = g_main_context_new();
    portal->cancellable = g_cancellable_new();
    *out_portal = portal;
    return ERR_OK;
}

static void portal_new_token(char out[PORTAL_TOKEN_BYTES]) {
    snprintf(out, PORTAL_TOKEN_BYTES, "clack_%u", atomic_fetch_add(&s_next_token, 1u));
}

static ErrCode portal_object_path(const ScreenPortal *portal, const char *kind, const char *token,
                                  char out[PORTAL_PATH_BYTES]) {
    const char *name = g_dbus_connection_get_unique_name(portal->bus);
    if (name == NULL || name[0] != ':') {
        return ERR_UNAVAILABLE;
    }
    char sender[64];
    int sender_len = snprintf(sender, sizeof(sender), "%s", &name[1]);
    if (sender_len < 0 || (size_t)sender_len >= sizeof(sender)) {
        return ERR_UNAVAILABLE;
    }
    for (size_t i = 0; sender[i] != '\0'; i++) {
        if (sender[i] == '.') {
            sender[i] = '_';
        }
    }
    int len = snprintf(out, PORTAL_PATH_BYTES, "%s/%s/%s/%s", PORTAL_PATH, kind, sender, token);
    return (len > 0 && (size_t)len < PORTAL_PATH_BYTES) ? ERR_OK : ERR_UNAVAILABLE;
}

static void portal_on_response(GDBusConnection *bus, const gchar *sender, const gchar *path, const gchar *interface,
                               const gchar *signal, GVariant *params, gpointer user_data) {
    (void)bus;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    PortalAnswer *answer = user_data;
    if (answer->has_answer || !g_variant_is_of_type(params, G_VARIANT_TYPE("(ua{sv})"))) {
        return;
    }
    g_variant_get(params, "(u@a{sv})", &answer->code, &answer->results);
    answer->has_answer = true;
}

static void portal_on_closed(GDBusConnection *bus, const gchar *sender, const gchar *path, const gchar *interface,
                             const gchar *signal, GVariant *params, gpointer user_data) {
    (void)bus;
    (void)sender;
    (void)path;
    (void)interface;
    (void)signal;
    (void)params;
    ScreenPortal *portal = user_data;
    portal->is_session_closed = true;
}

static void portal_send_close(const ScreenPortal *portal, const char *path, const char *interface) {
    g_dbus_connection_call(portal->bus, PORTAL_BUS_NAME, path, interface, "Close", NULL, NULL,
                           G_DBUS_CALL_FLAGS_NO_AUTO_START, PORTAL_CALL_MS, NULL, NULL, NULL);
}

static GVariant *portal_call(const ScreenPortal *portal, const char *interface, const char *method, GVariant *params,
                             const char *reply_type) {
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_sync(portal->bus, PORTAL_BUS_NAME, PORTAL_PATH, interface, method, params,
                                                  G_VARIANT_TYPE(reply_type), G_DBUS_CALL_FLAGS_NONE, PORTAL_CALL_MS,
                                                  portal->cancellable, &error);
    if (reply == NULL && !g_cancellable_is_cancelled(portal->cancellable)) {
        LOG_WARN("screen sharing portal: %s failed: %s", method, (error != NULL) ? error->message : "unknown error");
    }
    g_clear_error(&error);
    return reply;
}

static uint32_t portal_read_uint(const ScreenPortal *portal, const char *property) {
    uint32_t value = 0;
    GVariant *reply = portal_call(portal, "org.freedesktop.DBus.Properties", "Get",
                                  g_variant_new("(ss)", PORTAL_SCREENCAST, property), "(v)");
    if (reply == NULL) {
        return 0;
    }
    GVariant *boxed = NULL;
    g_variant_get(reply, "(v)", &boxed);
    if (g_variant_is_of_type(boxed, G_VARIANT_TYPE_UINT32)) {
        value = g_variant_get_uint32(boxed);
    }
    g_variant_unref(boxed);
    g_variant_unref(reply);
    return value;
}

static ErrCode portal_request(ScreenPortal *portal, const char *method, const char *token, GVariant *params,
                              GVariant **out_results) {
    *out_results = NULL;
    GVariant *owned_params = g_variant_ref_sink(params);
    PortalAnswer answer = {0};
    char path[PORTAL_PATH_BYTES];
    ErrCode err = portal_object_path(portal, "request", token, path);
    if (err != ERR_OK) {
        g_variant_unref(owned_params);
        return err;
    }
    guint subscription = g_dbus_connection_signal_subscribe(portal->bus, PORTAL_BUS_NAME, PORTAL_REQUEST, "Response",
                                                            path, NULL, G_DBUS_SIGNAL_FLAGS_NONE, portal_on_response,
                                                            &answer, NULL);
    GVariant *reply = portal_call(portal, PORTAL_SCREENCAST, method, owned_params, "(o)");
    g_variant_unref(owned_params);
    while (reply != NULL && !answer.has_answer && !g_cancellable_is_cancelled(portal->cancellable)) {
        (void)g_main_context_iteration(portal->context, TRUE);
    }
    g_dbus_connection_signal_unsubscribe(portal->bus, subscription);

    if (!answer.has_answer) {
        err = ERR_UNAVAILABLE;
        if (reply != NULL) {
            portal_send_close(portal, path, PORTAL_REQUEST);
        }
    } else if (answer.code != 0u) {
        err = (answer.code == 1u) ? ERR_FORBIDDEN : ERR_UNAVAILABLE;
        g_variant_unref(answer.results);
    } else {
        *out_results = answer.results;
    }
    if (reply != NULL) {
        g_variant_unref(reply);
    }
    return err;
}

static ErrCode portal_create_session(ScreenPortal *portal) {
    char token[PORTAL_TOKEN_BYTES];
    char session_token[PORTAL_TOKEN_BYTES];
    portal_new_token(token);
    portal_new_token(session_token);
    ErrCode err = portal_object_path(portal, "session", session_token, portal->session_path);
    if (err != ERR_OK) {
        return err;
    }
    portal->closed_subscription = g_dbus_connection_signal_subscribe(
        portal->bus, PORTAL_BUS_NAME, PORTAL_SESSION, "Closed", portal->session_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        portal_on_closed, portal, NULL);
    portal->has_session = true;

    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token));
    g_variant_builder_add(&options, "{sv}", "session_handle_token", g_variant_new_string(session_token));
    GVariant *results = NULL;
    err = portal_request(portal, "CreateSession", token, g_variant_new("(a{sv})", &options), &results);
    if (err != ERR_OK) {
        return err;
    }
    const char *handle = NULL;
    bool is_expected = g_variant_lookup(results, "session_handle", "&s", &handle) &&
                       strcmp(handle, portal->session_path) == 0;
    g_variant_unref(results);
    return is_expected ? ERR_OK : ERR_UNAVAILABLE;
}

static ErrCode portal_select_sources(ScreenPortal *portal, uint32_t source_types) {
    uint32_t types = source_types & portal_read_uint(portal, "AvailableSourceTypes");
    uint32_t cursor_modes = portal_read_uint(portal, "AvailableCursorModes");
    if (types == 0u) {
        return ERR_UNAVAILABLE;
    }
    char token[PORTAL_TOKEN_BYTES];
    portal_new_token(token);
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token));
    g_variant_builder_add(&options, "{sv}", "types", g_variant_new_uint32(types));
    g_variant_builder_add(&options, "{sv}", "multiple", g_variant_new_boolean(FALSE));
    if ((cursor_modes & PORTAL_CURSOR_IN_FRAME) != 0u) {
        g_variant_builder_add(&options, "{sv}", "cursor_mode", g_variant_new_uint32(PORTAL_CURSOR_IN_FRAME));
    }
    GVariant *results = NULL;
    ErrCode err = portal_request(portal, "SelectSources", token,
                                 g_variant_new("(oa{sv})", portal->session_path, &options), &results);
    if (err == ERR_OK) {
        g_variant_unref(results);
    }
    return err;
}

static ErrCode portal_start(ScreenPortal *portal, uint32_t *out_node_id) {
    char token[PORTAL_TOKEN_BYTES];
    portal_new_token(token);
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token));
    GVariant *results = NULL;
    ErrCode err = portal_request(portal, "Start", token,
                                 g_variant_new("(osa{sv})", portal->session_path, "", &options), &results);
    if (err != ERR_OK) {
        return err;
    }
    GVariant *streams = g_variant_lookup_value(results, "streams", G_VARIANT_TYPE("a(ua{sv})"));
    err = ERR_UNAVAILABLE;
    if (streams != NULL && g_variant_n_children(streams) > 0u) {
        g_variant_get_child(streams, 0u, "(u@a{sv})", out_node_id, NULL);
        err = ERR_OK;
    }
    if (streams != NULL) {
        g_variant_unref(streams);
    }
    g_variant_unref(results);
    return err;
}

static ErrCode portal_open_remote(const ScreenPortal *portal, int *out_fd) {
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    GUnixFDList *fds = NULL;
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_with_unix_fd_list_sync(
        portal->bus, PORTAL_BUS_NAME, PORTAL_PATH, PORTAL_SCREENCAST, "OpenPipeWireRemote",
        g_variant_new("(oa{sv})", portal->session_path, &options), G_VARIANT_TYPE("(h)"), G_DBUS_CALL_FLAGS_NONE,
        PORTAL_CALL_MS, NULL, &fds, portal->cancellable, &error);
    if (reply != NULL && fds != NULL) {
        gint32 index = -1;
        g_variant_get(reply, "(h)", &index);
        if (index >= 0 && index < g_unix_fd_list_get_length(fds)) {
            *out_fd = g_unix_fd_list_get(fds, index, NULL);
        }
    }
    if (reply != NULL) {
        g_variant_unref(reply);
    }
    if (fds != NULL) {
        g_object_unref(fds);
    }
    g_clear_error(&error);
    return (*out_fd >= 0) ? ERR_OK : ERR_UNAVAILABLE;
}

ErrCode screen_portal_open(ScreenPortal *portal, uint32_t source_types, int *out_fd, uint32_t *out_node_id) {
    if (portal == NULL || out_fd == NULL || out_node_id == NULL || portal->bus != NULL) {
        return ERR_INVALID_ARG;
    }
    *out_fd = -1;
    g_main_context_push_thread_default(portal->context);
    ErrCode err = ERR_UNAVAILABLE;
    portal->bus = g_bus_get_sync(G_BUS_TYPE_SESSION, portal->cancellable, NULL);
    if (portal->bus != NULL) {
        g_dbus_connection_set_exit_on_close(portal->bus, FALSE);
        err = portal_create_session(portal);
    }
    if (err == ERR_OK) {
        err = portal_select_sources(portal, source_types);
    }
    if (err == ERR_OK) {
        err = portal_start(portal, out_node_id);
    }
    if (err == ERR_OK) {
        err = portal_open_remote(portal, out_fd);
    }
    g_main_context_pop_thread_default(portal->context);
    if (err != ERR_OK && g_cancellable_is_cancelled(portal->cancellable)) {
        return ERR_PEER_CLOSED;
    }
    return err;
}

bool screen_portal_wait(ScreenPortal *portal) {
    if (portal->is_session_closed || g_cancellable_is_cancelled(portal->cancellable)) {
        return false;
    }
    (void)g_main_context_iteration(portal->context, TRUE);
    return !portal->is_session_closed && !g_cancellable_is_cancelled(portal->cancellable);
}

void screen_portal_wake(ScreenPortal *portal) {
    g_main_context_wakeup(portal->context);
}

void screen_portal_cancel(ScreenPortal *portal) {
    g_cancellable_cancel(portal->cancellable);
    g_main_context_wakeup(portal->context);
}

void screen_portal_end_session(ScreenPortal *portal) {
    if (!portal->has_session) {
        return;
    }
    g_dbus_connection_signal_unsubscribe(portal->bus, portal->closed_subscription);
    if (!portal->is_session_closed) {
        portal_send_close(portal, portal->session_path, PORTAL_SESSION);
        (void)g_dbus_connection_flush_sync(portal->bus, NULL, NULL);
    }
    portal->has_session = false;
}

void screen_portal_destroy(ScreenPortal **portal) {
    if (portal == NULL || *portal == NULL) {
        return;
    }
    ScreenPortal *p = *portal;
    if (p->bus != NULL) {
        screen_portal_end_session(p);
        g_object_unref(p->bus);
    }
    g_object_unref(p->cancellable);
    g_main_context_unref(p->context);
    free(p);
    *portal = NULL;
}
