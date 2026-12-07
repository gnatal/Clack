#include "media/ff_source.h"

#include <libavutil/avutil.h>
#include <libavutil/log.h>
#include <stdio.h>
#include <string.h>

#include "core/attachment.h"

#define FF_IO_BUFFER_BYTES 32768
// Real attachments have one or two streams. A file declaring dozens is
// refused before FFmpeg opens a decoder for each of them.
#define FF_MAX_STREAMS     8

// Demuxers we let FFmpeg pick when it probes the bytes (names as in
// `ffmpeg -demuxers`; "mov" covers mp4/m4a, "matroska" covers webm).
// Notably absent: hls, concat, image2 with patterns, and anything that can
// reference other files or URLs.
static const char FF_FORMAT_WHITELIST[] =
    "png_pipe,jpeg_pipe,gif,webp_pipe,apng,webp_anim,mp3,aac,ogg,wav,flac,mov,matroska";

// Decoders (codec->name) we let FFmpeg run.
static const char FF_CODEC_WHITELIST[] =
    "png,mjpeg,gif,webp,apng,webp_anim,"
    "mp3float,mp3,aac,aac_fixed,vorbis,opus,libopus,flac,"
    "pcm_s16le,pcm_s16be,pcm_s24le,pcm_s32le,pcm_f32le,pcm_u8,"
    "h264,hevc,vp8,vp9,libvpx,libvpx-vp9,av1,libdav1d,mpeg4";

struct FfSource {
    ByteSlice data;
    size_t pos;
    AVIOContext *avio;
    AVFormatContext *fmt;
};

void ff_init_logging(void) {
    // FFmpeg describes every malformed file it meets, including hostile ones;
    // our ErrCodes already report failures, so its log stays silent.
    av_log_set_level(AV_LOG_QUIET);
}

static int ff_mem_read(void *opaque, uint8_t *buf, int buf_size) {
    FfSource *src = opaque;
    size_t left = src->data.len - src->pos;
    if (left == 0 || buf_size <= 0) {
        return AVERROR_EOF;
    }
    size_t n = (left < (size_t)buf_size) ? left : (size_t)buf_size;
    memcpy(buf, &src->data.ptr[src->pos], n);
    src->pos += n;
    return (int)n;
}

static int64_t ff_mem_seek(void *opaque, int64_t offset, int whence) {
    FfSource *src = opaque;
    int64_t size = (int64_t)src->data.len;
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) {
        return size;
    }
    int64_t base = 0;
    if (whence == SEEK_CUR) {
        base = (int64_t)src->pos;
    } else if (whence == SEEK_END) {
        base = size;
    } else if (whence != SEEK_SET) {
        return AVERROR(EINVAL);
    }
    // Overflow-safe bounds check (offset is attacker-influenced via the file).
    if ((offset > 0 && offset > size - base) || (offset < 0 && -offset > base)) {
        return AVERROR(EINVAL);
    }
    src->pos = (size_t)(base + offset);
    return (int64_t)src->pos;
}

// Refuses every attempt by a demuxer to open another file or URL.
static int ff_io_open_denied(struct AVFormatContext *s, AVIOContext **pb, const char *url, int flags,
                             AVDictionary **options) {
    (void)s;
    (void)pb;
    (void)url;
    (void)flags;
    (void)options;
    return AVERROR(EPERM);
}

static ErrCode ff_source_alloc_io(FfSource *src) {
    uint8_t *buffer = av_malloc(FF_IO_BUFFER_BYTES);
    if (buffer == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    src->avio = avio_alloc_context(buffer, FF_IO_BUFFER_BYTES, 0, src, ff_mem_read, NULL, ff_mem_seek);
    if (src->avio == NULL) {
        av_free(buffer);
        return ERR_OUT_OF_MEMORY;
    }
    src->fmt = avformat_alloc_context();
    if (src->fmt == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    src->fmt->pb = src->avio;
    src->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    src->fmt->io_open = ff_io_open_denied;
    return ERR_OK;
}

// avformat_find_stream_info may decode a few frames, so every stream's
// decoder gets the same whitelist and pixel cap as ours.
static ErrCode ff_find_stream_info(AVFormatContext *fmt) {
    unsigned count = fmt->nb_streams;
    if (count == 0 || count > FF_MAX_STREAMS) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    AVDictionary *opts[FF_MAX_STREAMS] = {0};
    for (unsigned i = 0; i < count; i++) {
        av_dict_set(&opts[i], "codec_whitelist", FF_CODEC_WHITELIST, 0);
        av_dict_set_int(&opts[i], "max_pixels", FF_MAX_SOURCE_PIXELS, 0);
        av_dict_set_int(&opts[i], "threads", 1, 0);
    }
    int rc = avformat_find_stream_info(fmt, opts);
    for (unsigned i = 0; i < count; i++) {
        av_dict_free(&opts[i]);
    }
    // Streams discovered while probing count too.
    return (rc < 0 || fmt->nb_streams > FF_MAX_STREAMS) ? ERR_UNSUPPORTED_FORMAT : ERR_OK;
}

ErrCode ff_source_open(ByteSlice data, FfSource **out_source) {
    if (data.ptr == NULL || data.len == 0 || data.len > ATTACH_MAX_BYTES || out_source == NULL) {
        return ERR_INVALID_ARG;
    }
    FfSource *src = av_mallocz(sizeof(*src));
    if (src == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    src->data = data;
    ErrCode err = ff_source_alloc_io(src);
    AVDictionary *opts = NULL;
    av_dict_set(&opts, "format_whitelist", FF_FORMAT_WHITELIST, 0);
    av_dict_set(&opts, "codec_whitelist", FF_CODEC_WHITELIST, 0);
    av_dict_set(&opts, "protocol_whitelist", "none", 0);
    av_dict_set_int(&opts, "max_streams", FF_MAX_STREAMS, 0);
    if (err == ERR_OK && avformat_open_input(&src->fmt, NULL, NULL, &opts) < 0) {
        err = ERR_UNSUPPORTED_FORMAT;  // avformat_open_input freed fmt on failure.
    }
    av_dict_free(&opts);
    if (err == ERR_OK) {
        err = ff_find_stream_info(src->fmt);
    }
    if (err != ERR_OK) {
        ff_source_close(&src);
        return err;
    }
    *out_source = src;
    return ERR_OK;
}

void ff_source_close(FfSource **source) {
    if (source == NULL || *source == NULL) {
        return;
    }
    FfSource *src = *source;
    avformat_close_input(&src->fmt);  // Does not free a custom pb.
    if (src->avio != NULL) {
        av_freep(&src->avio->buffer);
        avio_context_free(&src->avio);
    }
    av_free(src);
    *source = NULL;
}

AVFormatContext *ff_source_format(FfSource *source) {
    return source->fmt;
}

int ff_find_video_stream(AVFormatContext *fmt) {
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        const AVStream *st = fmt->streams[i];
        bool is_cover = (st->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0;
        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !is_cover) {
            return (int)i;
        }
    }
    return -1;
}

int ff_find_audio_stream(AVFormatContext *fmt) {
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            return (int)i;
        }
    }
    return -1;
}

bool ff_dimensions_ok(int width, int height) {
    if (width <= 0 || height <= 0 || width > FF_MAX_SOURCE_SIDE || height > FF_MAX_SOURCE_SIDE) {
        return false;
    }
    return (uint64_t)width * (uint64_t)height <= FF_MAX_SOURCE_PIXELS;
}

ErrCode ff_open_decoder(const AVStream *stream, int threads, AVCodecContext **out_ctx) {
    const AVCodecParameters *par = stream->codecpar;
    if (par->codec_type == AVMEDIA_TYPE_VIDEO && !ff_dimensions_ok(par->width, par->height)) {
        return ERR_TOO_LARGE;  // Checked before the decoder allocates anything.
    }
    const AVCodec *codec = avcodec_find_decoder(par->codec_id);
    if (codec == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (ctx == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    AVDictionary *opts = NULL;
    av_dict_set(&opts, "codec_whitelist", FF_CODEC_WHITELIST, 0);
    av_dict_set_int(&opts, "max_pixels", FF_MAX_SOURCE_PIXELS, 0);
    av_dict_set_int(&opts, "threads", threads, 0);
    ErrCode err = ERR_OK;
    if (avcodec_parameters_to_context(ctx, par) < 0 || avcodec_open2(ctx, codec, &opts) < 0) {
        err = ERR_UNSUPPORTED_FORMAT;
    }
    av_dict_free(&opts);
    if (err != ERR_OK) {
        avcodec_free_context(&ctx);
        return err;
    }
    ctx->pkt_timebase = stream->time_base;
    *out_ctx = ctx;
    return ERR_OK;
}

uint32_t ff_duration_ms(const AVFormatContext *fmt) {
    if (fmt->duration <= 0) {
        return 0;
    }
    int64_t ms = fmt->duration / (AV_TIME_BASE / 1000);
    if (ms <= 0) {
        return 0;
    }
    return (ms > (int64_t)ATTACH_MAX_DURATION_MS) ? ATTACH_MAX_DURATION_MS : (uint32_t)ms;
}
