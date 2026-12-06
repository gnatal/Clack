#include "media/decode.h"

#include <libswscale/swscale.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "media/ff_source.h"
#include "media/sniff.h"

// A video whose first picture is not decoded within this many packets is
// treated as broken (bounds the work a hostile file can cause).
#define DECODE_MAX_PACKETS 600

void media_fit_size(uint32_t w, uint32_t h, uint32_t max_side, uint32_t *out_w, uint32_t *out_h) {
    if (w == 0 || h == 0 || max_side == 0) {
        *out_w = 1;
        *out_h = 1;
        return;
    }
    uint32_t tw = w;
    uint32_t th = h;
    if (w >= h && w > max_side) {
        tw = max_side;
        th = (uint32_t)(((uint64_t)h * max_side) / w);
    } else if (h > w && h > max_side) {
        th = max_side;
        tw = (uint32_t)(((uint64_t)w * max_side) / h);
    }
    *out_w = (tw == 0) ? 1u : tw;
    *out_h = (th == 0) ? 1u : th;
}

void media_init(void) {
    ff_init_logging();
}

void media_image_free(MediaImage *image) {
    if (image == NULL) {
        return;
    }
    bigbuf_free(image->pixels);
    image->pixels = NULL;
    image->width = 0;
    image->height = 0;
}

// ===========================================================================
// Probe
// ===========================================================================

ErrCode media_probe(ByteSlice data, MediaInfo *out_info) {
    if (out_info == NULL) {
        return ERR_INVALID_ARG;
    }
    FfSource *src = NULL;
    ErrCode err = ff_source_open(data, &src);
    if (err != ERR_OK) {
        return err;
    }
    AVFormatContext *fmt = ff_source_format(src);
    MediaInfo info = {0};
    int video = ff_find_video_stream(fmt);
    if (video >= 0) {
        const AVCodecParameters *par = fmt->streams[video]->codecpar;
        if (ff_dimensions_ok(par->width, par->height)) {
            info.has_video = true;
            info.width = (uint32_t)par->width;
            info.height = (uint32_t)par->height;
        }
    }
    info.has_audio = ff_find_audio_stream(fmt) >= 0;
    info.duration_ms = ff_duration_ms(fmt);
    ff_source_close(&src);
    *out_info = info;
    return (info.has_video || info.has_audio) ? ERR_OK : ERR_UNSUPPORTED_FORMAT;
}

AttachKind media_classify(ByteSlice data, MediaInfo *out_info) {
    MediaInfo info = {0};
    AttachKind kind = media_sniff(data);
    if (kind != ATTACH_KIND_FILE && media_probe(data, &info) != ERR_OK) {
        kind = ATTACH_KIND_FILE;
    }
    bool is_consistent = (kind == ATTACH_KIND_FILE) ||
                         (kind == ATTACH_KIND_IMAGE && info.has_video) ||
                         (kind == ATTACH_KIND_VIDEO && info.has_video) ||
                         (kind == ATTACH_KIND_AUDIO && info.has_audio);
    if (!is_consistent) {
        kind = ATTACH_KIND_FILE;
    }
    if (out_info != NULL) {
        *out_info = info;
    }
    return kind;
}

// ===========================================================================
// Thumbnail
// ===========================================================================

// Pulls one decoded frame, feeding packets of `stream` as needed.
static ErrCode decode_first_frame(AVFormatContext *fmt, AVCodecContext *ctx, int stream,
                                  AVFrame *frame) {
    AVPacket *pkt = av_packet_alloc();
    if (pkt == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_UNSUPPORTED_FORMAT;
    bool is_draining = false;
    for (int packets = 0; packets < DECODE_MAX_PACKETS; packets++) {
        int rc = avcodec_receive_frame(ctx, frame);
        if (rc == 0) {
            err = ERR_OK;
            break;
        }
        if (rc != AVERROR(EAGAIN) || is_draining) {
            break;  // Decoder error, or flushed without a picture.
        }
        rc = av_read_frame(fmt, pkt);
        if (rc < 0) {
            avcodec_send_packet(ctx, NULL);  // End of input: flush the decoder.
            is_draining = true;
            continue;
        }
        if (pkt->stream_index == stream) {
            avcodec_send_packet(ctx, pkt);  // Bad packets are reported by receive.
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    return err;
}

static ErrCode decode_scale_to_rgba(const AVFrame *frame, uint32_t max_side, MediaImage *out) {
    if (!ff_dimensions_ok(frame->width, frame->height)) {
        return ERR_TOO_LARGE;
    }
    uint32_t w = 0;
    uint32_t h = 0;
    media_fit_size((uint32_t)frame->width, (uint32_t)frame->height, max_side, &w, &h);
    // w, h <= MEDIA_MAX_THUMB_SIDE, so this cannot overflow.
    size_t bytes = (size_t)w * (size_t)h * 4u;
    uint8_t *pixels = bigbuf_alloc(bytes);
    if (pixels == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    struct SwsContext *sws = sws_getContext(frame->width, frame->height, (enum AVPixelFormat)frame->format,
                                            (int)w, (int)h, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
    if (sws == NULL) {
        bigbuf_free(pixels);
        return ERR_UNSUPPORTED_FORMAT;
    }
    uint8_t *dst[4] = {pixels, NULL, NULL, NULL};
    int dst_pitch[4] = {(int)(w * 4u), 0, 0, 0};
    int rows = sws_scale(sws, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height,
                         dst, dst_pitch);
    sws_freeContext(sws);
    if (rows <= 0) {
        bigbuf_free(pixels);
        return ERR_UNSUPPORTED_FORMAT;
    }
    out->pixels = pixels;
    out->width = w;
    out->height = h;
    return ERR_OK;
}

ErrCode media_decode_thumbnail(ByteSlice data, uint32_t max_side, MediaImage *out_image) {
    if (out_image == NULL || max_side == 0) {
        return ERR_INVALID_ARG;
    }
    if (max_side > MEDIA_MAX_THUMB_SIDE) {
        max_side = MEDIA_MAX_THUMB_SIDE;
    }
    FfSource *src = NULL;
    AVCodecContext *ctx = NULL;
    AVFrame *frame = NULL;
    ErrCode err = ff_source_open(data, &src);
    int stream = (err == ERR_OK) ? ff_find_video_stream(ff_source_format(src)) : -1;
    if (err == ERR_OK && stream < 0) {
        err = ERR_UNSUPPORTED_FORMAT;
    }
    if (err == ERR_OK) {
        err = ff_open_decoder(ff_source_format(src)->streams[stream], 1, &ctx);
    }
    if (err == ERR_OK) {
        frame = av_frame_alloc();
        err = (frame != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    }
    if (err == ERR_OK) {
        err = decode_first_frame(ff_source_format(src), ctx, stream, frame);
    }
    if (err == ERR_OK) {
        err = decode_scale_to_rgba(frame, max_side, out_image);
    }
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    ff_source_close(&src);
    return err;
}
