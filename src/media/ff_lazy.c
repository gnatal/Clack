// Part 22: FFmpeg on demand (see ff_lazy.h). Linked into the desktop client
// in place of the FFmpeg libraries (CMake property CLACK_FFMPEG_LAZY).
//
// Each wrapper below has exactly FFmpeg's prototype: this file includes the
// FFmpeg headers, so the compiler rejects any wrapper whose signature drifts
// from the installed FFmpeg. The pointer each wrapper calls is declared with
// __typeof__ of the real function for the same reason.
//
// To call a new FFmpeg function from media code: add its pointer, its row
// in FF_SYMBOLS and a wrapper here; the client's link fails until you do.

#include "media/ff_lazy.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include "core/log.h"
#include "platform/plat_dl.h"

#define FF_PATH_BYTES 1024u

typedef enum {
    FF_LIB_AVUTIL,
    FF_LIB_SWRESAMPLE,
    FF_LIB_SWSCALE,
    FF_LIB_AVCODEC,
    FF_LIB_AVFORMAT,
    FF_LIB_COUNT,
} FfLib;

// Base names and the ABI major version this build was compiled against: a
// library with another major has another ABI, so it is never loaded.
typedef struct {
    const char *name;
    int major;
} FfLibInfo;

static const FfLibInfo FF_LIBS[FF_LIB_COUNT] = {
    [FF_LIB_AVUTIL] = {"avutil", LIBAVUTIL_VERSION_MAJOR},
    [FF_LIB_SWRESAMPLE] = {"swresample", LIBSWRESAMPLE_VERSION_MAJOR},
    [FF_LIB_SWSCALE] = {"swscale", LIBSWSCALE_VERSION_MAJOR},
    [FF_LIB_AVCODEC] = {"avcodec", LIBAVCODEC_VERSION_MAJOR},
    [FF_LIB_AVFORMAT] = {"avformat", LIBAVFORMAT_VERSION_MAJOR},
};

static __typeof__(av_channel_layout_default) *s_av_channel_layout_default;
static __typeof__(av_dict_free) *s_av_dict_free;
static __typeof__(av_dict_set) *s_av_dict_set;
static __typeof__(av_dict_set_int) *s_av_dict_set_int;
static __typeof__(av_frame_alloc) *s_av_frame_alloc;
static __typeof__(av_frame_free) *s_av_frame_free;
static __typeof__(av_frame_get_buffer) *s_av_frame_get_buffer;
static __typeof__(av_frame_make_writable) *s_av_frame_make_writable;
static __typeof__(av_frame_unref) *s_av_frame_unref;
static __typeof__(av_free) *s_av_free;
static __typeof__(av_freep) *s_av_freep;
static __typeof__(av_log_set_level) *s_av_log_set_level;
static __typeof__(av_malloc) *s_av_malloc;
static __typeof__(av_mallocz) *s_av_mallocz;
static __typeof__(av_opt_set) *s_av_opt_set;
static __typeof__(av_opt_set_int) *s_av_opt_set_int;
static __typeof__(av_opt_set_q) *s_av_opt_set_q;
static __typeof__(av_rescale_q) *s_av_rescale_q;
static __typeof__(swr_alloc_set_opts2) *s_swr_alloc_set_opts2;
static __typeof__(swr_convert) *s_swr_convert;
static __typeof__(swr_free) *s_swr_free;
static __typeof__(swr_get_out_samples) *s_swr_get_out_samples;
static __typeof__(swr_init) *s_swr_init;
static __typeof__(sws_freeContext) *s_sws_freeContext;
static __typeof__(sws_getCachedContext) *s_sws_getCachedContext;
static __typeof__(sws_getContext) *s_sws_getContext;
static __typeof__(sws_scale) *s_sws_scale;
static __typeof__(av_new_packet) *s_av_new_packet;
static __typeof__(av_packet_alloc) *s_av_packet_alloc;
static __typeof__(av_packet_free) *s_av_packet_free;
static __typeof__(av_packet_move_ref) *s_av_packet_move_ref;
static __typeof__(av_packet_rescale_ts) *s_av_packet_rescale_ts;
static __typeof__(av_packet_unref) *s_av_packet_unref;
static __typeof__(avcodec_alloc_context3) *s_avcodec_alloc_context3;
static __typeof__(avcodec_find_decoder) *s_avcodec_find_decoder;
static __typeof__(avcodec_find_encoder) *s_avcodec_find_encoder;
static __typeof__(avcodec_find_encoder_by_name) *s_avcodec_find_encoder_by_name;
static __typeof__(avcodec_flush_buffers) *s_avcodec_flush_buffers;
static __typeof__(avcodec_free_context) *s_avcodec_free_context;
static __typeof__(avcodec_open2) *s_avcodec_open2;
static __typeof__(avcodec_parameters_from_context) *s_avcodec_parameters_from_context;
static __typeof__(avcodec_parameters_to_context) *s_avcodec_parameters_to_context;
static __typeof__(avcodec_receive_frame) *s_avcodec_receive_frame;
static __typeof__(avcodec_receive_packet) *s_avcodec_receive_packet;
static __typeof__(avcodec_send_frame) *s_avcodec_send_frame;
static __typeof__(avcodec_send_packet) *s_avcodec_send_packet;
static __typeof__(av_interleaved_write_frame) *s_av_interleaved_write_frame;
static __typeof__(av_read_frame) *s_av_read_frame;
static __typeof__(av_seek_frame) *s_av_seek_frame;
static __typeof__(av_write_trailer) *s_av_write_trailer;
static __typeof__(avformat_alloc_context) *s_avformat_alloc_context;
static __typeof__(avformat_alloc_output_context2) *s_avformat_alloc_output_context2;
static __typeof__(avformat_close_input) *s_avformat_close_input;
static __typeof__(avformat_find_stream_info) *s_avformat_find_stream_info;
static __typeof__(avformat_free_context) *s_avformat_free_context;
static __typeof__(avformat_new_stream) *s_avformat_new_stream;
static __typeof__(avformat_open_input) *s_avformat_open_input;
static __typeof__(avformat_write_header) *s_avformat_write_header;
static __typeof__(avio_alloc_context) *s_avio_alloc_context;
static __typeof__(avio_closep) *s_avio_closep;
static __typeof__(avio_context_free) *s_avio_context_free;
static __typeof__(avio_flush) *s_avio_flush;
static __typeof__(avio_open) *s_avio_open;

typedef struct {
    FfLib lib;
    const char *name;
    void *slot;  // Address of the s_* pointer to fill.
} FfSymbol;

static const FfSymbol FF_SYMBOLS[] = {
    {FF_LIB_AVUTIL, "av_channel_layout_default", &s_av_channel_layout_default},
    {FF_LIB_AVUTIL, "av_dict_free", &s_av_dict_free},
    {FF_LIB_AVUTIL, "av_dict_set", &s_av_dict_set},
    {FF_LIB_AVUTIL, "av_dict_set_int", &s_av_dict_set_int},
    {FF_LIB_AVUTIL, "av_frame_alloc", &s_av_frame_alloc},
    {FF_LIB_AVUTIL, "av_frame_free", &s_av_frame_free},
    {FF_LIB_AVUTIL, "av_frame_get_buffer", &s_av_frame_get_buffer},
    {FF_LIB_AVUTIL, "av_frame_make_writable", &s_av_frame_make_writable},
    {FF_LIB_AVUTIL, "av_frame_unref", &s_av_frame_unref},
    {FF_LIB_AVUTIL, "av_free", &s_av_free},
    {FF_LIB_AVUTIL, "av_freep", &s_av_freep},
    {FF_LIB_AVUTIL, "av_log_set_level", &s_av_log_set_level},
    {FF_LIB_AVUTIL, "av_malloc", &s_av_malloc},
    {FF_LIB_AVUTIL, "av_mallocz", &s_av_mallocz},
    {FF_LIB_AVUTIL, "av_opt_set", &s_av_opt_set},
    {FF_LIB_AVUTIL, "av_opt_set_int", &s_av_opt_set_int},
    {FF_LIB_AVUTIL, "av_opt_set_q", &s_av_opt_set_q},
    {FF_LIB_AVUTIL, "av_rescale_q", &s_av_rescale_q},
    {FF_LIB_SWRESAMPLE, "swr_alloc_set_opts2", &s_swr_alloc_set_opts2},
    {FF_LIB_SWRESAMPLE, "swr_convert", &s_swr_convert},
    {FF_LIB_SWRESAMPLE, "swr_free", &s_swr_free},
    {FF_LIB_SWRESAMPLE, "swr_get_out_samples", &s_swr_get_out_samples},
    {FF_LIB_SWRESAMPLE, "swr_init", &s_swr_init},
    {FF_LIB_SWSCALE, "sws_freeContext", &s_sws_freeContext},
    {FF_LIB_SWSCALE, "sws_getCachedContext", &s_sws_getCachedContext},
    {FF_LIB_SWSCALE, "sws_getContext", &s_sws_getContext},
    {FF_LIB_SWSCALE, "sws_scale", &s_sws_scale},
    {FF_LIB_AVCODEC, "av_new_packet", &s_av_new_packet},
    {FF_LIB_AVCODEC, "av_packet_alloc", &s_av_packet_alloc},
    {FF_LIB_AVCODEC, "av_packet_free", &s_av_packet_free},
    {FF_LIB_AVCODEC, "av_packet_move_ref", &s_av_packet_move_ref},
    {FF_LIB_AVCODEC, "av_packet_rescale_ts", &s_av_packet_rescale_ts},
    {FF_LIB_AVCODEC, "av_packet_unref", &s_av_packet_unref},
    {FF_LIB_AVCODEC, "avcodec_alloc_context3", &s_avcodec_alloc_context3},
    {FF_LIB_AVCODEC, "avcodec_find_decoder", &s_avcodec_find_decoder},
    {FF_LIB_AVCODEC, "avcodec_find_encoder", &s_avcodec_find_encoder},
    {FF_LIB_AVCODEC, "avcodec_find_encoder_by_name", &s_avcodec_find_encoder_by_name},
    {FF_LIB_AVCODEC, "avcodec_flush_buffers", &s_avcodec_flush_buffers},
    {FF_LIB_AVCODEC, "avcodec_free_context", &s_avcodec_free_context},
    {FF_LIB_AVCODEC, "avcodec_open2", &s_avcodec_open2},
    {FF_LIB_AVCODEC, "avcodec_parameters_from_context", &s_avcodec_parameters_from_context},
    {FF_LIB_AVCODEC, "avcodec_parameters_to_context", &s_avcodec_parameters_to_context},
    {FF_LIB_AVCODEC, "avcodec_receive_frame", &s_avcodec_receive_frame},
    {FF_LIB_AVCODEC, "avcodec_receive_packet", &s_avcodec_receive_packet},
    {FF_LIB_AVCODEC, "avcodec_send_frame", &s_avcodec_send_frame},
    {FF_LIB_AVCODEC, "avcodec_send_packet", &s_avcodec_send_packet},
    {FF_LIB_AVFORMAT, "av_interleaved_write_frame", &s_av_interleaved_write_frame},
    {FF_LIB_AVFORMAT, "av_read_frame", &s_av_read_frame},
    {FF_LIB_AVFORMAT, "av_seek_frame", &s_av_seek_frame},
    {FF_LIB_AVFORMAT, "av_write_trailer", &s_av_write_trailer},
    {FF_LIB_AVFORMAT, "avformat_alloc_context", &s_avformat_alloc_context},
    {FF_LIB_AVFORMAT, "avformat_alloc_output_context2", &s_avformat_alloc_output_context2},
    {FF_LIB_AVFORMAT, "avformat_close_input", &s_avformat_close_input},
    {FF_LIB_AVFORMAT, "avformat_find_stream_info", &s_avformat_find_stream_info},
    {FF_LIB_AVFORMAT, "avformat_free_context", &s_avformat_free_context},
    {FF_LIB_AVFORMAT, "avformat_new_stream", &s_avformat_new_stream},
    {FF_LIB_AVFORMAT, "avformat_open_input", &s_avformat_open_input},
    {FF_LIB_AVFORMAT, "avformat_write_header", &s_avformat_write_header},
    {FF_LIB_AVFORMAT, "avio_alloc_context", &s_avio_alloc_context},
    {FF_LIB_AVFORMAT, "avio_closep", &s_avio_closep},
    {FF_LIB_AVFORMAT, "avio_context_free", &s_avio_context_free},
    {FF_LIB_AVFORMAT, "avio_flush", &s_avio_flush},
    {FF_LIB_AVFORMAT, "avio_open", &s_avio_open},
};

static pthread_once_t g_ff_once = PTHREAD_ONCE_INIT;
static atomic_bool g_ff_loaded = false;
// av_log_set_level before the load is remembered, not a reason to load.
static atomic_int g_ff_log_level = AV_LOG_QUIET;
static PlatLib *g_ff_libs[FF_LIB_COUNT];

// The file name of one library on this OS, e.g. libavcodec.62.dylib,
// libavcodec.so.62 or avcodec-62.dll.
static bool ff_lib_file_name(FfLib lib, char *out, size_t out_size) {
    const FfLibInfo *info = &FF_LIBS[lib];
#if defined(_WIN32)
    int n = snprintf(out, out_size, "%s-%d.dll", info->name, info->major);
#elif defined(__APPLE__)
    int n = snprintf(out, out_size, "lib%s.%d.dylib", info->name, info->major);
#else
    int n = snprintf(out, out_size, "lib%s.so.%d", info->name, info->major);
#endif
    return n > 0 && (size_t)n < out_size;
}

static bool ff_try_open(const char *dir, const char *file, PlatLib **out_lib) {
    char path[FF_PATH_BYTES] = {0};
    int n = 0;
    if (dir == NULL) {
        n = snprintf(path, sizeof(path), "%s", file);
    } else {
        n = snprintf(path, sizeof(path), "%s/%s", dir, file);
    }
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return false;
    }
    return plat_dl_open(path, out_lib) == ERR_OK;
}

// Search order: libraries shipped with the app first (Clack.app's
// Contents/libs, an AppImage's usr/lib, the Windows install folder), then
// the OS search path, then the directory FFmpeg was found in at build time
// (Homebrew's prefix, which dlopen does not search by itself).
static bool ff_open_lib(FfLib lib, const char *exe_dir) {
    char file[128] = {0};
    if (!ff_lib_file_name(lib, file, sizeof(file))) {
        return false;
    }
    if (exe_dir != NULL) {
        char bundled[FF_PATH_BYTES] = {0};
        int n = snprintf(bundled, sizeof(bundled), "%s/../libs", exe_dir);
        if (n > 0 && (size_t)n < sizeof(bundled) && ff_try_open(bundled, file, &g_ff_libs[lib])) {
            return true;
        }
        if (ff_try_open(exe_dir, file, &g_ff_libs[lib])) {
            return true;
        }
    }
    if (ff_try_open(NULL, file, &g_ff_libs[lib])) {
        return true;
    }
#if defined(CLACK_FFMPEG_LIBDIR)
    if (ff_try_open(CLACK_FFMPEG_LIBDIR, file, &g_ff_libs[lib])) {
        return true;
    }
#endif
    LOG_WARN("media: could not load %s; media previews and calls are unavailable", file);
    return false;
}

static void ff_unload_all(void) {
    for (size_t i = 0; i < FF_LIB_COUNT; i++) {
        plat_dl_close(&g_ff_libs[i]);
    }
}

static bool ff_resolve_all(void) {
    for (size_t i = 0; i < sizeof(FF_SYMBOLS) / sizeof(FF_SYMBOLS[0]); i++) {
        const FfSymbol *sym = &FF_SYMBOLS[i];
        PlatDlFn fn = plat_dl_sym(g_ff_libs[sym->lib], sym->name);
        if (fn == NULL) {
            LOG_WARN("media: FFmpeg has no symbol %s", sym->name);
            return false;
        }
        // Every s_* pointer is a function pointer like PlatDlFn: copy the
        // representation (a cast between function pointer types would also
        // do, but cannot be written once for the whole table).
        memcpy(sym->slot, &fn, sizeof(fn));
    }
    return true;
}

static void ff_load_once(void) {
    char exe_dir[FF_PATH_BYTES] = {0};
    const char *dir = (plat_dl_exe_dir(exe_dir, sizeof(exe_dir)) == ERR_OK) ? exe_dir : NULL;
    for (size_t i = 0; i < FF_LIB_COUNT; i++) {
        if (!ff_open_lib((FfLib)i, dir)) {
            ff_unload_all();
            return;
        }
    }
    if (!ff_resolve_all()) {
        ff_unload_all();
        return;
    }
    // Hostile files make FFmpeg log; keep it as quiet as media_init asked.
    s_av_log_set_level(atomic_load(&g_ff_log_level));
    LOG_INFO("media: FFmpeg loaded on first use (avcodec %d)", LIBAVCODEC_VERSION_MAJOR);
    atomic_store(&g_ff_loaded, true);
}

// Called by every wrapper, possibly from several worker threads at once:
// pthread_once runs the load exactly once and makes the others wait for it.
static bool ff_lazy_ensure(void) {
    if (atomic_load(&g_ff_loaded)) {
        return true;
    }
    pthread_once(&g_ff_once, ff_load_once);
    return atomic_load(&g_ff_loaded);
}

bool ff_lazy_is_loaded(void) {
    return atomic_load(&g_ff_loaded);
}

bool ff_lazy_load(void) {
    return ff_lazy_ensure();
}

// ---------------------------------------------------------------------------
// Wrappers (FFmpeg's own prototypes)
// ---------------------------------------------------------------------------

void av_log_set_level(int level) {
    atomic_store(&g_ff_log_level, level);
    if (atomic_load(&g_ff_loaded)) {
        s_av_log_set_level(level);
    }
}

void av_channel_layout_default(AVChannelLayout *ch_layout, int nb_channels) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_channel_layout_default(ch_layout, nb_channels);
}

void av_dict_free(AVDictionary **m) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_dict_free(m);
}

int av_dict_set(AVDictionary **pm, const char *key, const char *value, int flags) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_dict_set(pm, key, value, flags);
}

int av_dict_set_int(AVDictionary **pm, const char *key, int64_t value, int flags) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_dict_set_int(pm, key, value, flags);
}

AVFrame *av_frame_alloc(void) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_av_frame_alloc();
}

void av_frame_free(AVFrame **frame) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_frame_free(frame);
}

int av_frame_get_buffer(AVFrame *frame, int align) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_frame_get_buffer(frame, align);
}

int av_frame_make_writable(AVFrame *frame) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_frame_make_writable(frame);
}

void av_frame_unref(AVFrame *frame) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_frame_unref(frame);
}

void av_free(void *ptr) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_free(ptr);
}

void av_freep(void *ptr) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_freep(ptr);
}

void *av_malloc(size_t size) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_av_malloc(size);
}

void *av_mallocz(size_t size) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_av_mallocz(size);
}

int av_opt_set(void *obj, const char *name, const char *val, int search_flags) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_opt_set(obj, name, val, search_flags);
}

int av_opt_set_int(void *obj, const char *name, int64_t val, int search_flags) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_opt_set_int(obj, name, val, search_flags);
}

int av_opt_set_q(void *obj, const char *name, AVRational val, int search_flags) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_opt_set_q(obj, name, val, search_flags);
}

int64_t av_rescale_q(int64_t a, AVRational bq, AVRational cq) {
    if (!ff_lazy_ensure()) {
        return 0;
    }
    return s_av_rescale_q(a, bq, cq);
}

int swr_alloc_set_opts2(struct SwrContext **ps, const AVChannelLayout *out_ch_layout, enum AVSampleFormat out_sample_fmt, int out_sample_rate, const AVChannelLayout *in_ch_layout, enum AVSampleFormat in_sample_fmt, int in_sample_rate, int log_offset, void *log_ctx) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_swr_alloc_set_opts2(ps, out_ch_layout, out_sample_fmt, out_sample_rate, in_ch_layout, in_sample_fmt, in_sample_rate, log_offset, log_ctx);
}

int swr_convert(struct SwrContext *s, uint8_t * const *out, int out_count, const uint8_t * const *in, int in_count) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_swr_convert(s, out, out_count, in, in_count);
}

void swr_free(struct SwrContext **s) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_swr_free(s);
}

int swr_get_out_samples(struct SwrContext *s, int in_samples) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_swr_get_out_samples(s, in_samples);
}

int swr_init(struct SwrContext *s) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_swr_init(s);
}

void sws_freeContext(struct SwsContext *swsContext) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_sws_freeContext(swsContext);
}

struct SwsContext *sws_getCachedContext(struct SwsContext *context, int srcW, int srcH, enum AVPixelFormat srcFormat, int dstW, int dstH, enum AVPixelFormat dstFormat, int flags, SwsFilter *srcFilter, SwsFilter *dstFilter, const double *param) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_sws_getCachedContext(context, srcW, srcH, srcFormat, dstW, dstH, dstFormat, flags, srcFilter, dstFilter, param);
}

struct SwsContext *sws_getContext(int srcW, int srcH, enum AVPixelFormat srcFormat, int dstW, int dstH, enum AVPixelFormat dstFormat, int flags, SwsFilter *srcFilter, SwsFilter *dstFilter, const double *param) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_sws_getContext(srcW, srcH, srcFormat, dstW, dstH, dstFormat, flags, srcFilter, dstFilter, param);
}

int sws_scale(struct SwsContext *c, const uint8_t *const srcSlice[], const int srcStride[], int srcSliceY, int srcSliceH, uint8_t *const dst[], const int dstStride[]) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_sws_scale(c, srcSlice, srcStride, srcSliceY, srcSliceH, dst, dstStride);
}

int av_new_packet(AVPacket *pkt, int size) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_new_packet(pkt, size);
}

AVPacket *av_packet_alloc(void) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_av_packet_alloc();
}

void av_packet_free(AVPacket **pkt) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_packet_free(pkt);
}

void av_packet_move_ref(AVPacket *dst, AVPacket *src) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_packet_move_ref(dst, src);
}

void av_packet_rescale_ts(AVPacket *pkt, AVRational tb_src, AVRational tb_dst) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_packet_rescale_ts(pkt, tb_src, tb_dst);
}

void av_packet_unref(AVPacket *pkt) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_av_packet_unref(pkt);
}

AVCodecContext *avcodec_alloc_context3(const AVCodec *codec) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_avcodec_alloc_context3(codec);
}

const AVCodec *avcodec_find_decoder(enum AVCodecID id) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_avcodec_find_decoder(id);
}

const AVCodec *avcodec_find_encoder(enum AVCodecID id) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_avcodec_find_encoder(id);
}

const AVCodec *avcodec_find_encoder_by_name(const char *name) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_avcodec_find_encoder_by_name(name);
}

void avcodec_flush_buffers(AVCodecContext *avctx) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_avcodec_flush_buffers(avctx);
}

void avcodec_free_context(AVCodecContext **avctx) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_avcodec_free_context(avctx);
}

int avcodec_open2(AVCodecContext *avctx, const AVCodec *codec, AVDictionary **options) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avcodec_open2(avctx, codec, options);
}

int avcodec_parameters_from_context(struct AVCodecParameters *par, const AVCodecContext *codec) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avcodec_parameters_from_context(par, codec);
}

int avcodec_parameters_to_context(AVCodecContext *codec, const struct AVCodecParameters *par) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avcodec_parameters_to_context(codec, par);
}

int avcodec_receive_frame(AVCodecContext *avctx, AVFrame *frame) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avcodec_receive_frame(avctx, frame);
}

int avcodec_receive_packet(AVCodecContext *avctx, AVPacket *avpkt) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avcodec_receive_packet(avctx, avpkt);
}

int avcodec_send_frame(AVCodecContext *avctx, const AVFrame *frame) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avcodec_send_frame(avctx, frame);
}

int avcodec_send_packet(AVCodecContext *avctx, const AVPacket *avpkt) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avcodec_send_packet(avctx, avpkt);
}

int av_interleaved_write_frame(AVFormatContext *s, AVPacket *pkt) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_interleaved_write_frame(s, pkt);
}

int av_read_frame(AVFormatContext *s, AVPacket *pkt) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_read_frame(s, pkt);
}

int av_seek_frame(AVFormatContext *s, int stream_index, int64_t timestamp, int flags) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_seek_frame(s, stream_index, timestamp, flags);
}

int av_write_trailer(AVFormatContext *s) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_av_write_trailer(s);
}

AVFormatContext *avformat_alloc_context(void) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_avformat_alloc_context();
}

int avformat_alloc_output_context2(AVFormatContext **ctx, const AVOutputFormat *oformat, const char *format_name, const char *filename) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avformat_alloc_output_context2(ctx, oformat, format_name, filename);
}

void avformat_close_input(AVFormatContext **s) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_avformat_close_input(s);
}

int avformat_find_stream_info(AVFormatContext *ic, AVDictionary **options) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avformat_find_stream_info(ic, options);
}

void avformat_free_context(AVFormatContext *s) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_avformat_free_context(s);
}

AVStream *avformat_new_stream(AVFormatContext *s, const struct AVCodec *c) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_avformat_new_stream(s, c);
}

int avformat_open_input(AVFormatContext **ps, const char *url, const AVInputFormat *fmt, AVDictionary **options) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avformat_open_input(ps, url, fmt, options);
}

int avformat_write_header(AVFormatContext *s, AVDictionary **options) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avformat_write_header(s, options);
}

AVIOContext *avio_alloc_context(unsigned char *buffer, int buffer_size, int write_flag, void *opaque, int (*read_packet)(void *opaque, uint8_t *buf, int buf_size), int (*write_packet)(void *opaque, const uint8_t *buf, int buf_size), int64_t (*seek)(void *opaque, int64_t offset, int whence)) {
    if (!ff_lazy_ensure()) {
        return NULL;
    }
    return s_avio_alloc_context(buffer, buffer_size, write_flag, opaque, read_packet, write_packet, seek);
}

int avio_closep(AVIOContext **s) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avio_closep(s);
}

void avio_context_free(AVIOContext **s) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_avio_context_free(s);
}

void avio_flush(AVIOContext *s) {
    if (!ff_lazy_ensure()) {
        return;
    }
    s_avio_flush(s);
}

int avio_open(AVIOContext **s, const char *url, int flags) {
    if (!ff_lazy_ensure()) {
        return AVERROR(ENOSYS);
    }
    return s_avio_open(s, url, flags);
}
