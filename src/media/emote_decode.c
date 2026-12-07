// Custom emote decoding (Part 4): every frame of a small still or animated
// image, scaled into fixed square cells of one RGBA strip.
//
// Emote bytes come from the hub and are hostile like any attachment. On top
// of the ff_source hardening (memory-only input, demuxer/decoder whitelists,
// pixel caps) emotes get much tighter limits, checked before any pixel
// buffer is allocated: EMOTE_MAX_BYTES of input, EMOTE_MAX_SIDE pixels per
// side (stream header AND every decoded frame) and EMOTE_MAX_FRAMES frames.
// A GIF with thousands of frames is refused, not truncated, so every client
// shows the same thing.

#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/emoji_data.h"
#include "media/decode.h"
#include "media/ff_source.h"

_Static_assert(MEDIA_EMOTE_MAX_FRAMES == EMOTE_MAX_FRAMES, "frame caps must agree");

// Packets read before giving up (frames plus a margin for headers/side data).
#define EMOTE_MAX_PACKETS (EMOTE_MAX_FRAMES * 4u + 16u)
#define EMOTE_MIN_DELAY_MS 20u
#define EMOTE_DEFAULT_DELAY_MS 100u
#define EMOTE_MAX_DELAY_MS 10000u

typedef struct {
    uint8_t *cells;  // MEDIA_EMOTE_MAX_FRAMES cells of frame_px^2 RGBA, zeroed.
    uint32_t frame_px;
    uint32_t count;
    uint16_t delays_ms[MEDIA_EMOTE_MAX_FRAMES];
    AVRational time_base;
} EmoteFrames;

void media_emote_free(MediaEmote *emote) {
    if (emote == NULL) {
        return;
    }
    bigbuf_free(emote->pixels);
    emote->pixels = NULL;
    emote->frame_count = 0;
}

static uint16_t emote_delay_ms(const AVFrame *frame, AVRational tb) {
    int64_t dur = frame->duration;
    if (dur <= 0 || tb.den <= 0 || tb.num <= 0 || dur > (int64_t)1000000000) {
        return EMOTE_DEFAULT_DELAY_MS;
    }
    int64_t ms = dur * tb.num * 1000 / tb.den;
    if (ms < (int64_t)EMOTE_MIN_DELAY_MS) {
        return EMOTE_DEFAULT_DELAY_MS;
    }
    return (ms > (int64_t)EMOTE_MAX_DELAY_MS) ? (uint16_t)EMOTE_MAX_DELAY_MS : (uint16_t)ms;
}

// Scales one decoded frame to fit its cell (up or down, aspect kept),
// centered on a transparent background.
static ErrCode emote_store_frame(EmoteFrames *frames, const AVFrame *frame) {
    if (frame->width <= 0 || frame->height <= 0 || frame->width > (int)EMOTE_MAX_SIDE ||
        frame->height > (int)EMOTE_MAX_SIDE) {
        return ERR_TOO_LARGE;
    }
    if (frames->count >= MEDIA_EMOTE_MAX_FRAMES) {
        return ERR_TOO_LARGE;
    }
    uint32_t px = frames->frame_px;
    uint32_t w = px;
    uint32_t h = px;
    if (frame->width >= frame->height) {
        h = (uint32_t)(((uint64_t)px * (uint64_t)frame->height) / (uint64_t)frame->width);
    } else {
        w = (uint32_t)(((uint64_t)px * (uint64_t)frame->width) / (uint64_t)frame->height);
    }
    w = (w == 0) ? 1u : w;
    h = (h == 0) ? 1u : h;
    struct SwsContext *sws = sws_getContext(frame->width, frame->height, (enum AVPixelFormat)frame->format,
                                            (int)w, (int)h, AV_PIX_FMT_RGBA, SWS_BILINEAR, NULL, NULL, NULL);
    if (sws == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    size_t cell_bytes = (size_t)px * px * 4u;
    uint8_t *cell = frames->cells + cell_bytes * frames->count;
    size_t offset = ((size_t)((px - h) / 2u) * px + (size_t)((px - w) / 2u)) * 4u;
    uint8_t *dst[4] = {cell + offset, NULL, NULL, NULL};
    int dst_pitch[4] = {(int)(px * 4u), 0, 0, 0};
    int rows = sws_scale(sws, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height, dst,
                         dst_pitch);
    sws_freeContext(sws);
    if (rows <= 0) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    frames->delays_ms[frames->count] = emote_delay_ms(frame, frames->time_base);
    frames->count++;
    return ERR_OK;
}

// Feeds packets and collects frames until the input ends.
static ErrCode emote_decode_all(AVFormatContext *fmt, AVCodecContext *ctx, int stream, EmoteFrames *frames) {
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    ErrCode err = (pkt != NULL && frame != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    bool is_draining = false;
    for (uint32_t packets = 0; err == ERR_OK && packets < EMOTE_MAX_PACKETS;) {
        int rc = avcodec_receive_frame(ctx, frame);
        if (rc == 0) {
            err = emote_store_frame(frames, frame);
            av_frame_unref(frame);
            continue;
        }
        if (rc != AVERROR(EAGAIN) || is_draining) {
            break;  // End of stream (or a decoder error after some frames).
        }
        if (av_read_frame(fmt, pkt) < 0) {
            avcodec_send_packet(ctx, NULL);
            is_draining = true;
            continue;
        }
        if (pkt->stream_index == stream) {
            avcodec_send_packet(ctx, pkt);
            packets++;
        }
        av_packet_unref(pkt);
    }
    av_frame_free(&frame);
    av_packet_free(&pkt);
    if (err == ERR_OK && frames->count == 0) {
        err = ERR_UNSUPPORTED_FORMAT;
    }
    return err;
}

// Copies the cells side by side into the final strip.
static ErrCode emote_build_strip(const EmoteFrames *frames, MediaEmote *out) {
    uint32_t px = frames->frame_px;
    size_t row_bytes = (size_t)px * 4u;
    size_t strip_pitch = row_bytes * frames->count;
    uint8_t *strip = bigbuf_alloc(strip_pitch * px);
    if (strip == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    for (uint32_t f = 0; f < frames->count; f++) {
        const uint8_t *cell = frames->cells + row_bytes * px * f;
        for (uint32_t y = 0; y < px; y++) {
            memcpy(strip + y * strip_pitch + f * row_bytes, cell + y * row_bytes, row_bytes);
        }
    }
    out->pixels = strip;
    out->frame_px = px;
    out->frame_count = frames->count;
    memcpy(out->delays_ms, frames->delays_ms, sizeof(out->delays_ms));
    return ERR_OK;
}

static ErrCode emote_open_stream(FfSource *src, int *out_stream, AVCodecContext **out_ctx) {
    AVFormatContext *fmt = ff_source_format(src);
    int stream = ff_find_video_stream(fmt);
    if (stream < 0) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    const AVCodecParameters *par = fmt->streams[stream]->codecpar;
    if (par->width <= 0 || par->height <= 0 || par->width > (int)EMOTE_MAX_SIDE ||
        par->height > (int)EMOTE_MAX_SIDE) {
        return ERR_TOO_LARGE;  // Before the decoder allocates anything.
    }
    *out_stream = stream;
    return ff_open_decoder(fmt->streams[stream], 1, out_ctx);
}

ErrCode media_decode_emote(ByteSlice data, uint32_t frame_px, MediaEmote *out_emote) {
    if (out_emote == NULL || data.ptr == NULL || frame_px == 0 || frame_px > EMOTE_MAX_SIDE) {
        return ERR_INVALID_ARG;
    }
    *out_emote = (MediaEmote){0};
    if (data.len == 0 || data.len > EMOTE_MAX_BYTES) {
        return ERR_TOO_LARGE;
    }
    EmoteFrames frames = {.frame_px = frame_px};
    FfSource *src = NULL;
    AVCodecContext *ctx = NULL;
    int stream = -1;
    ErrCode err = ff_source_open(data, &src);
    if (err == ERR_OK) {
        err = emote_open_stream(src, &stream, &ctx);
    }
    if (err == ERR_OK) {
        // frame_px <= 128 and 64 frames: at most 4 MiB, no overflow possible.
        frames.cells = bigbuf_alloc((size_t)frame_px * frame_px * 4u * MEDIA_EMOTE_MAX_FRAMES);
        err = (frames.cells != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    }
    if (err == ERR_OK) {
        memset(frames.cells, 0, (size_t)frame_px * frame_px * 4u * MEDIA_EMOTE_MAX_FRAMES);
        frames.time_base = ff_source_format(src)->streams[stream]->time_base;
        err = emote_decode_all(ff_source_format(src), ctx, stream, &frames);
    }
    if (err == ERR_OK) {
        err = emote_build_strip(&frames, out_emote);
    }
    bigbuf_free(frames.cells);
    avcodec_free_context(&ctx);
    ff_source_close(&src);
    return err;
}
