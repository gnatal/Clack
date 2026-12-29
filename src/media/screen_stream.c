#include "media/screen_stream.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <pipewire/pipewire.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>

#include "core/log.h"
#include "media/screen_frame.h"
#include "platform/plat_dl.h"

#define PIPEWIRE_SONAME  "libpipewire-0.3.so.0"
#define STREAM_POD_BYTES 1024u
#define STREAM_MAX_FPS   15u

struct ScreenStream {
    ScreenStreamEndedFn ended_fn;
    void *userdata;
    uint32_t target_w;
    uint32_t target_h;
    struct pw_thread_loop *loop;
    struct pw_context *context;
    struct pw_core *core;
    struct pw_stream *stream;
    struct spa_hook listener;
    struct spa_video_info_raw format;
    bool has_format;
    struct pw_buffer *latest;
    uint8_t *i420;
    size_t i420_bytes;
    bool has_picture;
    bool has_warned;
    atomic_bool has_ended;
};

typedef struct {
    __typeof__(pw_init) *init;
    __typeof__(pw_thread_loop_new) *thread_loop_new;
    __typeof__(pw_thread_loop_destroy) *thread_loop_destroy;
    __typeof__(pw_thread_loop_get_loop) *thread_loop_get_loop;
    __typeof__(pw_thread_loop_start) *thread_loop_start;
    __typeof__(pw_thread_loop_stop) *thread_loop_stop;
    __typeof__(pw_thread_loop_lock) *thread_loop_lock;
    __typeof__(pw_thread_loop_unlock) *thread_loop_unlock;
    __typeof__(pw_context_new) *context_new;
    __typeof__(pw_context_destroy) *context_destroy;
    __typeof__(pw_context_connect_fd) *context_connect_fd;
    __typeof__(pw_core_disconnect) *core_disconnect;
    __typeof__(pw_properties_new) *properties_new;
    __typeof__(pw_stream_new) *stream_new;
    __typeof__(pw_stream_destroy) *stream_destroy;
    __typeof__(pw_stream_add_listener) *stream_add_listener;
    __typeof__(pw_stream_connect) *stream_connect;
    __typeof__(pw_stream_update_params) *stream_update_params;
    __typeof__(pw_stream_set_error) *stream_set_error;
    __typeof__(pw_stream_dequeue_buffer) *stream_dequeue_buffer;
    __typeof__(pw_stream_queue_buffer) *stream_queue_buffer;
} PipeWireApi;

typedef struct {
    const char *name;
    void *slot;
} PipeWireSymbol;

static PipeWireApi s_pw;
static PlatLib *s_pw_lib;
static bool s_is_pw_ready;
static pthread_once_t s_pw_once = PTHREAD_ONCE_INIT;

static const PipeWireSymbol k_symbols[] = {
    {"pw_init", &s_pw.init},
    {"pw_thread_loop_new", &s_pw.thread_loop_new},
    {"pw_thread_loop_destroy", &s_pw.thread_loop_destroy},
    {"pw_thread_loop_get_loop", &s_pw.thread_loop_get_loop},
    {"pw_thread_loop_start", &s_pw.thread_loop_start},
    {"pw_thread_loop_stop", &s_pw.thread_loop_stop},
    {"pw_thread_loop_lock", &s_pw.thread_loop_lock},
    {"pw_thread_loop_unlock", &s_pw.thread_loop_unlock},
    {"pw_context_new", &s_pw.context_new},
    {"pw_context_destroy", &s_pw.context_destroy},
    {"pw_context_connect_fd", &s_pw.context_connect_fd},
    {"pw_core_disconnect", &s_pw.core_disconnect},
    {"pw_properties_new", &s_pw.properties_new},
    {"pw_stream_new", &s_pw.stream_new},
    {"pw_stream_destroy", &s_pw.stream_destroy},
    {"pw_stream_add_listener", &s_pw.stream_add_listener},
    {"pw_stream_connect", &s_pw.stream_connect},
    {"pw_stream_update_params", &s_pw.stream_update_params},
    {"pw_stream_set_error", &s_pw.stream_set_error},
    {"pw_stream_dequeue_buffer", &s_pw.stream_dequeue_buffer},
    {"pw_stream_queue_buffer", &s_pw.stream_queue_buffer},
};

static void stream_load_pipewire(void) {
    if (plat_dl_open(PIPEWIRE_SONAME, &s_pw_lib) != ERR_OK) {
        LOG_WARN("screen sharing needs PipeWire: %s was not found", PIPEWIRE_SONAME);
        return;
    }
    for (size_t i = 0; i < sizeof(k_symbols) / sizeof(k_symbols[0]); i++) {
        PlatDlFn fn = plat_dl_sym(s_pw_lib, k_symbols[i].name);
        if (fn == NULL) {
            LOG_WARN("screen sharing: PipeWire has no %s", k_symbols[i].name);
            plat_dl_close(&s_pw_lib);
            return;
        }
        memcpy(k_symbols[i].slot, &fn, sizeof(fn));
    }
    s_pw.init(NULL, NULL);
    s_is_pw_ready = true;
}

static void stream_mark_ended(ScreenStream *s) {
    if (!atomic_exchange(&s->has_ended, true)) {
        s->ended_fn(s->userdata);
    }
}

static void stream_drop_latest(ScreenStream *s) {
    if (s->latest != NULL) {
        s_pw.stream_queue_buffer(s->stream, s->latest);
        s->latest = NULL;
    }
}

static void stream_on_state(void *userdata, enum pw_stream_state old, enum pw_stream_state state, const char *error) {
    (void)old;
    ScreenStream *s = userdata;
    if (state == PW_STREAM_STATE_ERROR) {
        LOG_WARN("screen sharing stream: %s", (error != NULL) ? error : "unknown error");
    }
    if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
        stream_mark_ended(s);
    }
}

static bool stream_pixel_format(enum spa_video_format format, ScreenPixelFormat *out) {
    if (format == SPA_VIDEO_FORMAT_BGRx || format == SPA_VIDEO_FORMAT_BGRA) {
        *out = SCREEN_PIXEL_BGRX;
    } else if (format == SPA_VIDEO_FORMAT_RGBx || format == SPA_VIDEO_FORMAT_RGBA) {
        *out = SCREEN_PIXEL_RGBX;
    } else if (format == SPA_VIDEO_FORMAT_BGR) {
        *out = SCREEN_PIXEL_BGR;
    } else if (format == SPA_VIDEO_FORMAT_RGB) {
        *out = SCREEN_PIXEL_RGB;
    } else {
        return false;
    }
    return true;
}

static bool stream_read_format(ScreenStream *s, const struct spa_pod *param) {
    struct spa_video_info info = {0};
    if (spa_format_parse(param, &info.media_type, &info.media_subtype) < 0 ||
        info.media_type != SPA_MEDIA_TYPE_video || info.media_subtype != SPA_MEDIA_SUBTYPE_raw ||
        spa_format_video_raw_parse(param, &info.info.raw) < 0) {
        return false;
    }
    ScreenPixelFormat unused;
    s->format = info.info.raw;
    return stream_pixel_format(s->format.format, &unused) && s->format.size.width <= SCREEN_FRAME_MAX_DIM &&
           s->format.size.height <= SCREEN_FRAME_MAX_DIM;
}

static void stream_on_param(void *userdata, uint32_t id, const struct spa_pod *param) {
    ScreenStream *s = userdata;
    if (id != SPA_PARAM_Format) {
        return;
    }
    stream_drop_latest(s);
    s->has_format = false;
    if (param == NULL) {
        return;
    }
    if (!stream_read_format(s, param)) {
        s_pw.stream_set_error(s->stream, -EINVAL, "unsupported screen format");
        return;
    }
    s->has_format = true;

    uint8_t bytes[STREAM_POD_BYTES];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(bytes, sizeof(bytes));
    const struct spa_pod *params[3];
    params[0] = spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr)));
    params[1] = spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
        SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
        SPA_PARAM_META_size, SPA_POD_Int((int32_t)sizeof(struct spa_meta_header)));
    params[2] = spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
        SPA_PARAM_META_type, SPA_POD_Id(SPA_META_VideoCrop),
        SPA_PARAM_META_size, SPA_POD_Int((int32_t)sizeof(struct spa_meta_region)));
    s_pw.stream_update_params(s->stream, params, 3u);
}

static void stream_on_remove_buffer(void *userdata, struct pw_buffer *buffer) {
    ScreenStream *s = userdata;
    if (s->latest == buffer) {
        s->latest = NULL;
    }
}

static bool stream_has_pixels(const struct pw_buffer *buffer) {
    const struct spa_buffer *data = buffer->buffer;
    if (data->n_datas == 0u || data->datas[0].data == NULL || data->datas[0].chunk == NULL) {
        return false;
    }
    const struct spa_meta_header *header = spa_buffer_find_meta_data(data, SPA_META_Header, sizeof(*header));
    if (header != NULL && (header->flags & SPA_META_HEADER_FLAG_CORRUPTED) != 0u) {
        return false;
    }
    const struct spa_chunk *chunk = data->datas[0].chunk;
    return chunk->size > 0u && ((uint32_t)chunk->flags & (uint32_t)SPA_CHUNK_FLAG_CORRUPTED) == 0u;
}

static void stream_on_process(void *userdata) {
    ScreenStream *s = userdata;
    struct pw_buffer *buffer = s_pw.stream_dequeue_buffer(s->stream);
    while (buffer != NULL) {
        if (s->has_format && stream_has_pixels(buffer)) {
            stream_drop_latest(s);
            s->latest = buffer;
        } else {
            s_pw.stream_queue_buffer(s->stream, buffer);
        }
        buffer = s_pw.stream_dequeue_buffer(s->stream);
    }
}

static const struct pw_stream_events k_stream_events = {
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = stream_on_state,
    .param_changed = stream_on_param,
    .remove_buffer = stream_on_remove_buffer,
    .process = stream_on_process,
};

static ScreenRect stream_crop(const struct spa_buffer *buffer, uint32_t width, uint32_t height) {
    ScreenRect full = {.w = width, .h = height};
    const struct spa_meta_region *crop = spa_buffer_find_meta_data(buffer, SPA_META_VideoCrop, sizeof(*crop));
    if (crop == NULL || !spa_meta_region_is_valid(crop) || crop->region.position.x < 0 ||
        crop->region.position.y < 0) {
        return full;
    }
    return (ScreenRect){.x = (uint32_t)crop->region.position.x,
                        .y = (uint32_t)crop->region.position.y,
                        .w = crop->region.size.width,
                        .h = crop->region.size.height};
}

static ErrCode stream_convert_latest(ScreenStream *s) {
    const struct spa_buffer *buffer = s->latest->buffer;
    const struct spa_data *data = &buffer->datas[0];
    uint32_t offset = data->chunk->offset;
    if (offset >= data->maxsize) {
        return ERR_MALFORMED_PACKET;
    }
    const uint8_t *base = data->data;
    ScreenFrame frame = {.pixels = {&base[offset], data->maxsize - offset},
                         .width = s->format.size.width,
                         .height = s->format.size.height,
                         .stride = data->chunk->stride,
                         .crop = stream_crop(buffer, s->format.size.width, s->format.size.height)};
    if (!stream_pixel_format(s->format.format, &frame.format)) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    return screen_frame_to_i420(&frame, s->target_w, s->target_h, s->i420, s->i420_bytes);
}

static ErrCode stream_connect(ScreenStream *s, uint32_t node_id) {
    struct pw_properties *props = s_pw.properties_new(
        PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen",
        "node.dont-fallback", "true", NULL);
    s->stream = s_pw.stream_new(s->core, "clack-screen-share", props);
    if (s->stream == NULL) {
        return ERR_UNAVAILABLE;
    }
    s_pw.stream_add_listener(s->stream, &s->listener, &k_stream_events, s);

    uint8_t bytes[STREAM_POD_BYTES];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(bytes, sizeof(bytes));
    const struct spa_pod *params[1];
    params[0] = spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format,
        SPA_POD_CHOICE_ENUM_Id(7, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRA,
                               SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA, SPA_VIDEO_FORMAT_BGR,
                               SPA_VIDEO_FORMAT_RGB),
        SPA_FORMAT_VIDEO_size,
        SPA_POD_CHOICE_RANGE_Rectangle(&SPA_RECTANGLE(1920u, 1080u), &SPA_RECTANGLE(2u, 2u),
                                       &SPA_RECTANGLE(SCREEN_FRAME_MAX_DIM, SCREEN_FRAME_MAX_DIM)),
        SPA_FORMAT_VIDEO_framerate,
        SPA_POD_CHOICE_RANGE_Fraction(&SPA_FRACTION(STREAM_MAX_FPS, 1u), &SPA_FRACTION(0u, 1u),
                                      &SPA_FRACTION(1000u, 1u)),
        SPA_FORMAT_VIDEO_maxFramerate,
        SPA_POD_CHOICE_RANGE_Fraction(&SPA_FRACTION(STREAM_MAX_FPS, 1u), &SPA_FRACTION(1u, 1u),
                                      &SPA_FRACTION(STREAM_MAX_FPS, 1u)));
    enum pw_stream_flags flags =
        PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_DONT_RECONNECT;
    int res = s_pw.stream_connect(s->stream, PW_DIRECTION_INPUT, node_id, flags, params, 1u);
    return (res >= 0) ? ERR_OK : ERR_UNAVAILABLE;
}

static ErrCode stream_start(ScreenStream *s, int fd, uint32_t node_id) {
    s->loop = s_pw.thread_loop_new("clack-screen", NULL);
    if (s->loop != NULL) {
        s->context = s_pw.context_new(s_pw.thread_loop_get_loop(s->loop), NULL, 0u);
    }
    if (s->context == NULL || s_pw.thread_loop_start(s->loop) < 0) {
        close(fd);
        return ERR_UNAVAILABLE;
    }
    s_pw.thread_loop_lock(s->loop);
    s->core = s_pw.context_connect_fd(s->context, fd, NULL, 0u);
    ErrCode err = (s->core != NULL) ? stream_connect(s, node_id) : ERR_UNAVAILABLE;
    s_pw.thread_loop_unlock(s->loop);
    return err;
}

ErrCode screen_stream_open(const ScreenStreamParams *params, ScreenStream **out_stream) {
    if (params == NULL || out_stream == NULL || params->fd < 0 || params->ended_fn == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_stream = NULL;
    (void)pthread_once(&s_pw_once, stream_load_pipewire);
    ScreenStream *s = s_is_pw_ready ? calloc(1u, sizeof(*s)) : NULL;
    if (s == NULL) {
        close(params->fd);
        return s_is_pw_ready ? ERR_OUT_OF_MEMORY : ERR_UNAVAILABLE;
    }
    s->ended_fn = params->ended_fn;
    s->userdata = params->userdata;
    s->target_w = params->target_w;
    s->target_h = params->target_h;
    s->i420_bytes = (size_t)s->target_w * s->target_h * 3u / 2u;
    atomic_init(&s->has_ended, false);
    s->i420 = malloc(s->i420_bytes);
    if (s->i420 == NULL) {
        close(params->fd);
        screen_stream_close(&s);
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = stream_start(s, params->fd, params->node_id);
    if (err != ERR_OK) {
        screen_stream_close(&s);
        return err;
    }
    *out_stream = s;
    return ERR_OK;
}

bool screen_stream_has_ended(const ScreenStream *stream) {
    return atomic_load(&stream->has_ended);
}

ErrCode screen_stream_grab_i420(ScreenStream *stream, uint8_t *out_i420, size_t out_cap) {
    if (stream == NULL || out_i420 == NULL || out_cap < stream->i420_bytes) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    s_pw.thread_loop_lock(stream->loop);
    if (stream->latest != NULL) {
        err = stream_convert_latest(stream);
        stream->has_picture = stream->has_picture || err == ERR_OK;
        if (err != ERR_OK && !stream->has_warned) {
            stream->has_warned = true;
            LOG_WARN("screen sharing: unusable frame: %s", err_str(err));
        }
        stream_drop_latest(stream);
    }
    s_pw.thread_loop_unlock(stream->loop);
    if (err != ERR_OK) {
        return err;
    }
    if (!stream->has_picture) {
        return ERR_BUSY;
    }
    memcpy(out_i420, stream->i420, stream->i420_bytes);
    return ERR_OK;
}

void screen_stream_close(ScreenStream **stream) {
    if (stream == NULL || *stream == NULL) {
        return;
    }
    ScreenStream *s = *stream;
    if (s->loop != NULL) {
        s_pw.thread_loop_stop(s->loop);
    }
    if (s->stream != NULL) {
        s_pw.stream_destroy(s->stream);
    }
    if (s->core != NULL) {
        s_pw.core_disconnect(s->core);
    }
    if (s->context != NULL) {
        s_pw.context_destroy(s->context);
    }
    if (s->loop != NULL) {
        s_pw.thread_loop_destroy(s->loop);
    }
    free(s->i420);
    free(s);
    *stream = NULL;
}
