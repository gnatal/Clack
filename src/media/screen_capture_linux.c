#include "media/screen_capture.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "media/call_video.h"
#if defined(CLACK_HAVE_SCREENCAST)
#include "media/screen_portal.h"
#include "media/screen_stream.h"
#endif

bool screen_capture_has_permission(void) {
    const char *wayland = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    return (wayland != NULL && wayland[0] != '\0') || (x11 != NULL && x11[0] != '\0');
}

bool screen_capture_request_permission(void) {
    return screen_capture_has_permission();
}

static void add_source(ScreenSource *source, uint64_t id, bool is_window, const char *name) {
    memset(source, 0, sizeof(*source));
    source->id = id;
    source->is_window = is_window;
    snprintf(source->name, sizeof(source->name), "%s", name);
}

ErrCode screen_capture_list_sources(ScreenSource *out_sources, uint32_t max_count, uint32_t *out_count) {
    if (out_sources == NULL || out_count == NULL || max_count == 0) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    if (!screen_capture_has_permission()) {
        return ERR_OK;
    }
    add_source(&out_sources[0], 1u, false, "Display (XDG Portal / PipeWire)");
    *out_count = 1u;
    if (max_count >= 2u) {
        add_source(&out_sources[1], 2u, true, "Window (XDG Portal / PipeWire)");
        *out_count = 2u;
    }
    return ERR_OK;
}

#if defined(CLACK_HAVE_SCREENCAST)

struct ScreenCapture {
    uint32_t target_w;
    uint32_t target_h;
    uint32_t source_types;
    ScreenPortal *portal;
    pthread_t thread;
    pthread_mutex_t lock;
    ScreenStream *stream;
    atomic_bool has_ended;
};

static void capture_on_stream_ended(void *userdata) {
    ScreenCapture *cap = userdata;
    screen_portal_wake(cap->portal);
}

static void capture_publish_stream(ScreenCapture *cap, ScreenStream *stream) {
    pthread_mutex_lock(&cap->lock);
    cap->stream = stream;
    pthread_mutex_unlock(&cap->lock);
}

static ErrCode capture_run(ScreenCapture *cap) {
    ScreenStreamParams params = {.fd = -1, .target_w = cap->target_w, .target_h = cap->target_h,
                                 .ended_fn = capture_on_stream_ended, .userdata = cap};
    ErrCode err = screen_portal_open(cap->portal, cap->source_types, &params.fd, &params.node_id);
    if (err != ERR_OK) {
        return err;
    }
    ScreenStream *stream = NULL;
    err = screen_stream_open(&params, &stream);
    if (err != ERR_OK) {
        return err;
    }
    capture_publish_stream(cap, stream);
    while (!screen_stream_has_ended(stream) && screen_portal_wait(cap->portal)) {
    }
    capture_publish_stream(cap, NULL);
    screen_stream_close(&stream);
    return ERR_OK;
}

static void *capture_thread_main(void *arg) {
    ScreenCapture *cap = arg;
    ErrCode err = capture_run(cap);
    screen_portal_end_session(cap->portal);
    if (err == ERR_FORBIDDEN) {
        LOG_INFO("screen sharing was cancelled in the system dialog");
    } else if (err != ERR_OK && err != ERR_PEER_CLOSED) {
        LOG_WARN("could not start screen sharing: %s", err_str(err));
    }
    atomic_store(&cap->has_ended, true);
    return NULL;
}

static uint32_t capture_source_types(uint64_t source_id, bool is_window) {
    if (source_id == 0u) {
        return SCREEN_PORTAL_MONITOR | SCREEN_PORTAL_WINDOW;
    }
    return is_window ? SCREEN_PORTAL_WINDOW : SCREEN_PORTAL_MONITOR;
}

static ErrCode capture_start(ScreenCapture *cap) {
    ErrCode err = screen_portal_create(&cap->portal);
    if (err != ERR_OK) {
        return err;
    }
    if (pthread_mutex_init(&cap->lock, NULL) != 0) {
        screen_portal_destroy(&cap->portal);
        return ERR_THREAD;
    }
    if (pthread_create(&cap->thread, NULL, capture_thread_main, cap) != 0) {
        pthread_mutex_destroy(&cap->lock);
        screen_portal_destroy(&cap->portal);
        return ERR_THREAD;
    }
    return ERR_OK;
}

ErrCode screen_capture_open(uint64_t source_id, bool is_window, uint32_t target_w, uint32_t target_h,
                            ScreenCapture **out_cap) {
    if (out_cap == NULL || target_w < 16u || target_h < 16u || target_w > CALL_VIDEO_MAX_W ||
        target_h > CALL_VIDEO_MAX_H || (target_w & 1u) != 0 || (target_h & 1u) != 0) {
        return ERR_INVALID_ARG;
    }
    *out_cap = NULL;
    if (!screen_capture_has_permission()) {
        return ERR_UNAVAILABLE;
    }
    ScreenCapture *cap = calloc(1u, sizeof(*cap));
    if (cap == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    cap->target_w = target_w;
    cap->target_h = target_h;
    cap->source_types = capture_source_types(source_id, is_window);
    atomic_init(&cap->has_ended, false);
    ErrCode err = capture_start(cap);
    if (err != ERR_OK) {
        free(cap);
        return err;
    }
    *out_cap = cap;
    return ERR_OK;
}

ErrCode screen_capture_grab_i420(ScreenCapture *cap, uint8_t *out_i420, size_t out_cap, uint32_t *out_w,
                                 uint32_t *out_h) {
    if (cap == NULL || out_i420 == NULL || out_w == NULL || out_h == NULL) {
        return ERR_INVALID_ARG;
    }
    if (out_cap < (size_t)cap->target_w * cap->target_h * 3u / 2u) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (atomic_load(&cap->has_ended)) {
        return ERR_PEER_CLOSED;
    }
    ErrCode err = ERR_BUSY;
    pthread_mutex_lock(&cap->lock);
    if (cap->stream != NULL) {
        err = screen_stream_grab_i420(cap->stream, out_i420, out_cap);
    }
    pthread_mutex_unlock(&cap->lock);
    *out_w = cap->target_w;
    *out_h = cap->target_h;
    return err;
}

void screen_capture_close(ScreenCapture **cap) {
    if (cap == NULL || *cap == NULL) {
        return;
    }
    ScreenCapture *c = *cap;
    screen_portal_cancel(c->portal);
    pthread_join(c->thread, NULL);
    pthread_mutex_destroy(&c->lock);
    screen_portal_destroy(&c->portal);
    free(c);
    *cap = NULL;
}

#else

ErrCode screen_capture_open(uint64_t source_id, bool is_window, uint32_t target_w, uint32_t target_h,
                            ScreenCapture **out_cap) {
    (void)source_id;
    (void)is_window;
    (void)target_w;
    (void)target_h;
    if (out_cap == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_cap = NULL;
    LOG_WARN("this build has no screen sharing: it needs GIO and libpipewire-0.3");
    return ERR_UNAVAILABLE;
}

ErrCode screen_capture_grab_i420(ScreenCapture *cap, uint8_t *out_i420, size_t out_cap, uint32_t *out_w,
                                 uint32_t *out_h) {
    (void)cap;
    (void)out_i420;
    (void)out_cap;
    (void)out_w;
    (void)out_h;
    return ERR_UNAVAILABLE;
}

void screen_capture_close(ScreenCapture **cap) {
    if (cap != NULL) {
        *cap = NULL;
    }
}

#endif
