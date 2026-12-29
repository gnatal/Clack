#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <SDL3/SDL.h>
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <pipewire/pipewire.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>

#include "crypto/crypto.h"
#include "media/call_engine.h"
#include "media/screen_capture.h"
#include "test_util.h"

#define SKIPPED        77
#define SRC_W          320u
#define SRC_H          200u
#define SRC_STRIDE     ((int32_t)(SRC_W * 4u))
#define SRC_BYTES      ((uint32_t)SRC_STRIDE * SRC_H)
#define CROP_X         20u
#define CROP_Y         10u
#define CROP_W         160u
#define CROP_H         90u
#define DST_W          640u
#define DST_H          360u
#define DST_BYTES      ((size_t)DST_W * DST_H * 3u / 2u)
#define WAIT_STEPS     500
#define WAIT_STEP_US   10000L

typedef enum {
    PORTAL_ALLOW = 0,
    PORTAL_DENY,
    PORTAL_NO_ANSWER,
} PortalMode;

typedef struct {
    GMainContext *context;
    GMainLoop *loop;
    GDBusConnection *bus;
    pthread_t thread;
    atomic_bool is_ready;
    atomic_int mode;
    atomic_uint node_id;
    atomic_uint asked_types;
    atomic_uint starts;
    atomic_uint request_closes;
    atomic_uint session_closes;
    atomic_bool should_close_session;
    char session_path[256];
} FakePortal;

typedef struct {
    struct pw_thread_loop *loop;
    struct pw_stream *stream;
    struct spa_source *timer;
    uint32_t frames;
} FakeScreen;

static FakePortal g_portal;

static const char k_portal_xml[] =
    "<node><interface name='org.freedesktop.portal.ScreenCast'>"
    "<method name='CreateSession'><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>"
    "<method name='SelectSources'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/>"
    "<arg type='o' direction='out'/></method>"
    "<method name='Start'><arg type='o' direction='in'/><arg type='s' direction='in'/>"
    "<arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>"
    "<method name='OpenPipeWireRemote'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/>"
    "<arg type='h' direction='out'/></method>"
    "<property name='AvailableSourceTypes' type='u' access='read'/>"
    "<property name='AvailableCursorModes' type='u' access='read'/>"
    "</interface></node>";

static int connect_pipewire(void) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (dir == NULL) {
        return -1;
    }
    int len = snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/pipewire-0", dir);
    if (len < 0 || (size_t)len >= sizeof(addr.sun_path)) {
        return -1;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd >= 0 && connect(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        fd = -1;
    }
    return fd;
}

static void portal_make_path(const char *sender, const char *kind, GVariant *options, const char *key, char out[256]) {
    const char *token = "missing";
    (void)g_variant_lookup(options, key, "&s", &token);
    char *name = g_strdelimit(g_strdup(&sender[1]), ".", '_');
    snprintf(out, 256u, "/org/freedesktop/portal/desktop/%s/%s/%s", kind, name, token);
    g_free(name);
}

static void portal_respond(const char *path, uint32_t code, GVariant *results) {
    g_dbus_connection_emit_signal(g_portal.bus, NULL, path, "org.freedesktop.portal.Request", "Response",
                                  g_variant_new("(u@a{sv})", code, results), NULL);
}

static GVariant *portal_streams(void) {
    GVariantBuilder streams;
    g_variant_builder_init(&streams, G_VARIANT_TYPE("a(ua{sv})"));
    g_variant_builder_add(&streams, "(ua{sv})", atomic_load(&g_portal.node_id), NULL);
    GVariantBuilder results;
    g_variant_builder_init(&results, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&results, "{sv}", "streams", g_variant_builder_end(&streams));
    return g_variant_builder_end(&results);
}

static GVariant *portal_session_result(void) {
    GVariantBuilder results;
    g_variant_builder_init(&results, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&results, "{sv}", "session_handle", g_variant_new_string(g_portal.session_path));
    return g_variant_builder_end(&results);
}

static void portal_open_remote(GDBusMethodInvocation *call) {
    int fd = connect_pipewire();
    GUnixFDList *fds = g_unix_fd_list_new();
    int index = g_unix_fd_list_append(fds, fd, NULL);
    close(fd);
    g_dbus_method_invocation_return_value_with_unix_fd_list(call, g_variant_new("(h)", index), fds);
    g_object_unref(fds);
}

static void portal_on_call(GDBusConnection *bus, const gchar *sender, const gchar *path, const gchar *interface,
                           const gchar *method, GVariant *params, GDBusMethodInvocation *call, gpointer user_data) {
    (void)bus;
    (void)path;
    (void)user_data;
    (void)interface;
    if (strcmp(method, "OpenPipeWireRemote") == 0) {
        portal_open_remote(call);
        return;
    }
    GVariant *options = g_variant_get_child_value(params, g_variant_n_children(params) - 1u);
    char request[256];
    portal_make_path(sender, "request", options, "handle_token", request);
    g_dbus_method_invocation_return_value(call, g_variant_new("(o)", request));
    if (strcmp(method, "CreateSession") == 0) {
        portal_make_path(sender, "session", options, "session_handle_token", g_portal.session_path);
        portal_respond(request, 0u, portal_session_result());
    } else if (strcmp(method, "SelectSources") == 0) {
        uint32_t types = 0;
        (void)g_variant_lookup(options, "types", "u", &types);
        atomic_store(&g_portal.asked_types, types);
        portal_respond(request, 0u, g_variant_new("a{sv}", NULL));
    } else if (atomic_load(&g_portal.mode) == PORTAL_ALLOW) {
        portal_respond(request, 0u, portal_streams());
    } else if (atomic_load(&g_portal.mode) == PORTAL_DENY) {
        portal_respond(request, 1u, g_variant_new("a{sv}", NULL));
    }
    if (strcmp(method, "Start") == 0) {
        atomic_fetch_add(&g_portal.starts, 1u);
    }
    g_variant_unref(options);
}

static GVariant *portal_on_property(GDBusConnection *bus, const gchar *sender, const gchar *path,
                                    const gchar *interface, const gchar *property, GError **error,
                                    gpointer user_data) {
    (void)bus;
    (void)sender;
    (void)path;
    (void)interface;
    (void)property;
    (void)error;
    (void)user_data;
    return g_variant_new_uint32(3u);
}

static const GDBusInterfaceVTable k_portal_vtable = {.method_call = portal_on_call,
                                                     .get_property = portal_on_property};

static GDBusMessage *portal_filter(GDBusConnection *bus, GDBusMessage *message, gboolean is_incoming, gpointer data) {
    (void)bus;
    (void)data;
    const char *member = g_dbus_message_get_member(message);
    const char *path = g_dbus_message_get_path(message);
    if (is_incoming && member != NULL && path != NULL && strcmp(member, "Close") == 0) {
        bool is_session = strstr(path, "/session/") != NULL;
        atomic_fetch_add(is_session ? &g_portal.session_closes : &g_portal.request_closes, 1u);
    }
    return message;
}

static gboolean portal_tick(gpointer user_data) {
    (void)user_data;
    if (atomic_exchange(&g_portal.should_close_session, false)) {
        g_dbus_connection_emit_signal(g_portal.bus, NULL, g_portal.session_path, "org.freedesktop.portal.Session",
                                      "Closed", NULL, NULL);
    }
    return G_SOURCE_CONTINUE;
}

static void *portal_main(void *arg) {
    (void)arg;
    g_main_context_push_thread_default(g_portal.context);
    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(k_portal_xml, NULL);
    guint object = g_dbus_connection_register_object(g_portal.bus, "/org/freedesktop/portal/desktop",
                                                     info->interfaces[0], &k_portal_vtable, NULL, NULL, NULL);
    guint filter = g_dbus_connection_add_filter(g_portal.bus, portal_filter, NULL, NULL);
    GVariant *reply = g_dbus_connection_call_sync(
        g_portal.bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
        g_variant_new("(su)", "org.freedesktop.portal.Desktop", 4u), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
    CHECK(object != 0u && reply != NULL);
    GSource *tick = g_timeout_source_new(20u);
    g_source_set_callback(tick, portal_tick, NULL, NULL);
    g_source_attach(tick, g_portal.context);
    atomic_store(&g_portal.is_ready, true);
    g_main_loop_run(g_portal.loop);
    g_source_destroy(tick);
    g_source_unref(tick);
    g_dbus_connection_remove_filter(g_portal.bus, filter);
    (void)g_dbus_connection_unregister_object(g_portal.bus, object);
    if (reply != NULL) {
        g_variant_unref(reply);
    }
    g_dbus_node_info_unref(info);
    g_main_context_pop_thread_default(g_portal.context);
    return NULL;
}

static bool portal_start(void) {
    const char *address = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (address == NULL) {
        return false;
    }
    g_portal.bus = g_dbus_connection_new_for_address_sync(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION, NULL,
        NULL, NULL);
    if (g_portal.bus == NULL) {
        return false;
    }
    g_portal.context = g_main_context_new();
    g_portal.loop = g_main_loop_new(g_portal.context, FALSE);
    if (pthread_create(&g_portal.thread, NULL, portal_main, NULL) != 0) {
        return false;
    }
    while (!atomic_load(&g_portal.is_ready)) {
        test_sleep_us(WAIT_STEP_US);
    }
    return true;
}

static void portal_stop(void) {
    g_main_loop_quit(g_portal.loop);
    pthread_join(g_portal.thread, NULL);
    g_main_loop_unref(g_portal.loop);
    (void)g_dbus_connection_close_sync(g_portal.bus, NULL, NULL);
    g_object_unref(g_portal.bus);
    g_main_context_unref(g_portal.context);
}

static void paint_window(uint8_t *pixels) {
    memset(pixels, 0, SRC_BYTES);
    for (size_t y = CROP_Y; y < CROP_Y + CROP_H; y++) {
        memset(&pixels[(y * SRC_W + CROP_X) * 4u], 0xFF, CROP_W * 4u);
    }
}

static void screen_on_process(void *userdata) {
    FakeScreen *screen = userdata;
    struct pw_buffer *buffer = pw_stream_dequeue_buffer(screen->stream);
    if (buffer == NULL) {
        return;
    }
    struct spa_data *data = &buffer->buffer->datas[0];
    bool is_first = screen->frames == 0u;
    if (data->data != NULL && data->maxsize >= SRC_BYTES) {
        if (is_first) {
            paint_window(data->data);
        }
        screen->frames++;
    }
    struct spa_meta_region *crop = spa_buffer_find_meta_data(buffer->buffer, SPA_META_VideoCrop, sizeof(*crop));
    if (crop != NULL) {
        crop->region = SPA_REGION(CROP_X, CROP_Y, CROP_W, CROP_H);
    }
    data->chunk->offset = 0u;
    data->chunk->stride = SRC_STRIDE;
    data->chunk->size = is_first ? SRC_BYTES : 0u;
    pw_stream_queue_buffer(screen->stream, buffer);
}

static void screen_on_timer(void *userdata, uint64_t expirations) {
    (void)expirations;
    FakeScreen *screen = userdata;
    pw_stream_trigger_process(screen->stream);
}

static void screen_on_state(void *userdata, enum pw_stream_state old, enum pw_stream_state state, const char *error) {
    (void)old;
    (void)error;
    FakeScreen *screen = userdata;
    struct timespec tick = {.tv_nsec = (state == PW_STREAM_STATE_STREAMING) ? 50000000L : 0L};
    pw_loop_update_timer(pw_thread_loop_get_loop(screen->loop), screen->timer, &tick, &tick, false);
}

static void screen_on_param(void *userdata, uint32_t id, const struct spa_pod *param) {
    FakeScreen *screen = userdata;
    if (id != SPA_PARAM_Format || param == NULL) {
        return;
    }
    uint8_t bytes[1024];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(bytes, sizeof(bytes));
    const struct spa_pod *params[2];
    params[0] = spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8), SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
        SPA_PARAM_BUFFERS_size, SPA_POD_Int((int32_t)SRC_BYTES), SPA_PARAM_BUFFERS_stride, SPA_POD_Int(SRC_STRIDE));
    params[1] = spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta, SPA_PARAM_META_type, SPA_POD_Id(SPA_META_VideoCrop),
        SPA_PARAM_META_size, SPA_POD_Int((int32_t)sizeof(struct spa_meta_region)));
    pw_stream_update_params(screen->stream, params, 2u);
}

static const struct pw_stream_events k_screen_events = {
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = screen_on_state,
    .param_changed = screen_on_param,
    .process = screen_on_process,
};

static void screen_connect(FakeScreen *screen) {
    uint8_t bytes[1024];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(bytes, sizeof(bytes));
    const struct spa_pod *params[1];
    params[0] = spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_Id(SPA_VIDEO_FORMAT_BGRx),
        SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&SPA_RECTANGLE(SRC_W, SRC_H)),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&SPA_FRACTION(0u, 1u)),
        SPA_FORMAT_VIDEO_maxFramerate,
        SPA_POD_CHOICE_RANGE_Fraction(&SPA_FRACTION(60u, 1u), &SPA_FRACTION(1u, 1u), &SPA_FRACTION(60u, 1u)));
    CHECK(pw_stream_connect(screen->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                            PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_MAP_BUFFERS, params, 1u) >= 0);
}

static void screen_start(FakeScreen *screen) {
    memset(screen, 0, sizeof(*screen));
    screen->loop = pw_thread_loop_new("fake-screen", NULL);
    struct pw_loop *loop = pw_thread_loop_get_loop(screen->loop);
    screen->timer = pw_loop_add_timer(loop, screen_on_timer, screen);
    screen->stream = pw_stream_new_simple(
        loop, "fake-screen", pw_properties_new(PW_KEY_MEDIA_CLASS, "Video/Source", PW_KEY_NODE_NAME, "fake-screen", NULL),
        &k_screen_events, screen);
    screen_connect(screen);
    pw_thread_loop_start(screen->loop);
    uint32_t id = SPA_ID_INVALID;
    for (int i = 0; i < WAIT_STEPS && id == SPA_ID_INVALID; i++) {
        test_sleep_us(WAIT_STEP_US);
        pw_thread_loop_lock(screen->loop);
        id = pw_stream_get_node_id(screen->stream);
        pw_thread_loop_unlock(screen->loop);
    }
    CHECK(id != SPA_ID_INVALID);
    atomic_store(&g_portal.node_id, id);
}

static void screen_stop(FakeScreen *screen) {
    if (screen->loop == NULL) {
        return;
    }
    pw_thread_loop_stop(screen->loop);
    pw_stream_destroy(screen->stream);
    pw_thread_loop_destroy(screen->loop);
    screen->loop = NULL;
}

static ErrCode wait_past(ScreenCapture *cap, ErrCode current, uint8_t *out) {
    uint32_t w = 0;
    uint32_t h = 0;
    ErrCode err = current;
    for (int i = 0; i < WAIT_STEPS && err == current; i++) {
        err = screen_capture_grab_i420(cap, out, DST_BYTES, &w, &h);
        test_sleep_us(WAIT_STEP_US);
    }
    return err;
}

static bool wait_for_count(const atomic_uint *counter, unsigned wanted) {
    for (int i = 0; i < WAIT_STEPS && atomic_load(counter) < wanted; i++) {
        test_sleep_us(WAIT_STEP_US);
    }
    return atomic_load(counter) >= wanted;
}

static ScreenCapture *open_share(PortalMode mode) {
    atomic_store(&g_portal.mode, mode);
    atomic_store(&g_portal.starts, 0u);
    atomic_store(&g_portal.session_closes, 0u);
    atomic_store(&g_portal.request_closes, 0u);
    ScreenCapture *cap = NULL;
    CHECK(screen_capture_open(0u, false, DST_W, DST_H, &cap) == ERR_OK);
    return cap;
}

static void test_share_shows_the_window(uint8_t *out) {
    FakeScreen screen;
    screen_start(&screen);
    ScreenCapture *cap = open_share(PORTAL_ALLOW);
    CHECK(wait_past(cap, ERR_BUSY, out) == ERR_OK);
    CHECK(atomic_load(&g_portal.asked_types) == 3u);
    CHECK(out[0] > 225u && out[(size_t)DST_W * DST_H - 1u] > 225u);

    test_sleep_us(300000L);
    memset(out, 0, DST_BYTES);
    uint32_t w = 0;
    uint32_t h = 0;
    CHECK(screen_capture_grab_i420(cap, out, DST_BYTES, &w, &h) == ERR_OK);
    CHECK(w == DST_W && h == DST_H && out[0] > 225u);
    screen_capture_close(&cap);
    CHECK(cap == NULL);
    CHECK(wait_for_count(&g_portal.session_closes, 1u));
    screen_stop(&screen);
}

static void test_denied_dialog_ends_the_share(uint8_t *out) {
    ScreenCapture *cap = open_share(PORTAL_DENY);
    CHECK(wait_past(cap, ERR_BUSY, out) == ERR_PEER_CLOSED);
    screen_capture_close(&cap);
}

static void test_closing_dismisses_the_dialog(uint8_t *out) {
    ScreenCapture *cap = open_share(PORTAL_NO_ANSWER);
    CHECK(wait_for_count(&g_portal.starts, 1u));
    uint32_t w = 0;
    uint32_t h = 0;
    CHECK(screen_capture_grab_i420(cap, out, DST_BYTES, &w, &h) == ERR_BUSY);
    gint64 before = g_get_monotonic_time();
    screen_capture_close(&cap);
    CHECK(g_get_monotonic_time() - before < 500000);
    CHECK(wait_for_count(&g_portal.request_closes, 1u));
    CHECK(wait_for_count(&g_portal.session_closes, 1u));
}

static void test_system_stop_ends_the_share(uint8_t *out) {
    FakeScreen screen;
    screen_start(&screen);
    ScreenCapture *cap = open_share(PORTAL_ALLOW);
    CHECK(wait_past(cap, ERR_BUSY, out) == ERR_OK);
    atomic_store(&g_portal.should_close_session, true);
    CHECK(wait_past(cap, ERR_OK, out) == ERR_PEER_CLOSED);
    screen_capture_close(&cap);
    screen_stop(&screen);
}

static void test_closed_window_ends_the_share(uint8_t *out) {
    FakeScreen screen;
    screen_start(&screen);
    ScreenCapture *cap = open_share(PORTAL_ALLOW);
    CHECK(wait_past(cap, ERR_BUSY, out) == ERR_OK);
    screen_stop(&screen);
    CHECK(wait_past(cap, ERR_OK, out) == ERR_PEER_CLOSED);
    screen_capture_close(&cap);
}

static bool wait_for_share(const CallEngine *engine, bool is_starting, bool is_live) {
    CallSnapshot snap = call_engine_snapshot(engine);
    for (int i = 0; i < WAIT_STEPS; i++) {
        if (snap.is_screen_starting == is_starting && snap.screen_enabled == is_live) {
            return true;
        }
        test_sleep_us(WAIT_STEP_US);
        snap = call_engine_snapshot(engine);
    }
    return false;
}

static void check_engine_share(CallEngine *engine, uint8_t *out) {
    atomic_store(&g_portal.mode, PORTAL_NO_ANSWER);
    call_engine_set_screen_share(engine, true);
    CallSnapshot snap = call_engine_snapshot(engine);
    CHECK(snap.is_screen_starting && !snap.screen_enabled);
    call_engine_set_screen_share(engine, false);
    snap = call_engine_snapshot(engine);
    CHECK(!snap.is_screen_starting && !snap.screen_enabled);

    atomic_store(&g_portal.mode, PORTAL_DENY);
    call_engine_set_screen_share(engine, true);
    CHECK(wait_for_share(engine, false, false));

    FakeScreen screen;
    screen_start(&screen);
    atomic_store(&g_portal.mode, PORTAL_ALLOW);
    call_engine_set_screen_share(engine, true);
    CHECK(wait_for_share(engine, false, true));
    test_sleep_us(200000L);
    uint32_t w = 0;
    uint32_t h = 0;
    uint32_t gen = 0;
    CHECK(call_engine_copy_video_frame(engine, true, 0u, out, DST_BYTES, &w, &h, &gen));
    CHECK(w == DST_W && h == DST_H && out[0] > 225u);
    atomic_store(&g_portal.should_close_session, true);
    CHECK(wait_for_share(engine, false, false));
    screen_stop(&screen);
}

static void test_call_goes_live_with_the_first_frame(uint8_t *out) {
    HuddleMedia *media = NULL;
    CallEngine *engine = NULL;
    CHECK(huddle_media_create(1u, 1u, &media) == ERR_OK);
    CHECK(call_engine_create(NULL, NULL, &engine) == ERR_OK);
    CallHuddleParams params = {.media = media, .hub_host = "127.0.0.1", .relay_udp_port = 9u, .is_muted = true};
    ErrCode err = call_engine_start_huddle(engine, &params);
    CHECK(err == ERR_OK);
    if (err == ERR_OK) {
        check_engine_share(engine, out);
    }
    call_engine_destroy(&engine);
    huddle_media_destroy(&media);
}

int main(void) {
    int fd = connect_pipewire();
    if (fd < 0 || !portal_start()) {
        fprintf(stderr, "screen_share_linux: skipped, no PipeWire daemon or D-Bus session\n");
        return SKIPPED;
    }
    close(fd);
    (void)setenv("WAYLAND_DISPLAY", "wayland-test", 1);
    pw_init(NULL, NULL);
    CHECK(crypto_init() == ERR_OK);
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    CHECK(SDL_Init(SDL_INIT_AUDIO));
    uint8_t *out = malloc(DST_BYTES);
    CHECK(out != NULL);
    if (out != NULL) {
        fprintf(stderr, "- share shows the window\n");
        test_share_shows_the_window(out);
        fprintf(stderr, "- denied dialog ends the share\n");
        test_denied_dialog_ends_the_share(out);
        fprintf(stderr, "- closing dismisses the dialog\n");
        test_closing_dismisses_the_dialog(out);
        fprintf(stderr, "- system stop ends the share\n");
        test_system_stop_ends_the_share(out);
        fprintf(stderr, "- closed window ends the share\n");
        test_closed_window_ends_the_share(out);
        fprintf(stderr, "- call goes live with the first frame\n");
        test_call_goes_live_with_the_first_frame(out);
    }
    SDL_Quit();
    free(out);
    portal_stop();
    return test_finish("screen_share_linux");
}
