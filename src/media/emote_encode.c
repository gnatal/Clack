// Turning an image the user picked into an emote every client accepts
// (Part 4). Runs on a media worker thread.
//
// The picked file is decoded under the source rules (emote_decode.c), fitted
// into 128 x 128 (never upscaled) and re-encoded as PNG, or APNG when
// animated, entirely in memory. If the result is over EMOTE_MAX_BYTES it is
// redone smaller (96, then 64 pixels), then with fewer frames. The final
// bytes go through media_decode_emote, the exact check every receiving
// client applies, so an upload is never accepted here and refused there.

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/emoji_data.h"
#include "media/decode.h"
#include "media/avatar.h"
#include "media/emote_internal.h"

// An encode growing past this could never be uploaded: stop it early.
#define EMOTE_ENCODE_MAX_BYTES (4u * 1024u * 1024u)
#define EMOTE_ENCODE_IO_BYTES 4096
// Animations are thinned down to this many frames at most before giving up.
#define EMOTE_MIN_FRAMES_TRIED 8u

static const uint32_t EMOTE_TRY_SIDES[] = {EMOTE_MAX_SIDE, 96u, 64u};
#define EMOTE_TRY_SIDE_COUNT (sizeof(EMOTE_TRY_SIDES) / sizeof(EMOTE_TRY_SIDES[0]))

// A growable in-memory file. It must be seekable: the APNG muxer writes a
// placeholder frame count in its header and seeks back to fix it at the end.
typedef struct {
    uint8_t *data;  // malloc'd.
    size_t len;     // Bytes written (the file size).
    size_t pos;     // Write position, <= len.
    size_t cap;
    bool is_full;  // Passed EMOTE_ENCODE_MAX_BYTES: the encode was abandoned.
} EncodeBuf;

static void encode_buf_reset(EncodeBuf *buf) {
    buf->len = 0;
    buf->pos = 0;
    buf->is_full = false;
}

static ErrCode encode_buf_write(EncodeBuf *buf, const uint8_t *bytes, size_t len) {
    if (buf->is_full || len > EMOTE_ENCODE_MAX_BYTES - buf->pos) {
        buf->is_full = true;
        return ERR_TOO_LARGE;
    }
    size_t end = buf->pos + len;
    if (end > buf->cap) {
        // Bounded by EMOTE_ENCODE_MAX_BYTES * 2: no overflow.
        size_t cap = (buf->cap > 0) ? buf->cap : 64u * 1024u;
        while (cap < end) {
            cap *= 2u;
        }
        uint8_t *grown = realloc(buf->data, cap);
        if (grown == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        buf->data = grown;
        buf->cap = cap;
    }
    memcpy(buf->data + buf->pos, bytes, len);
    buf->pos = end;
    buf->len = (end > buf->len) ? end : buf->len;
    return ERR_OK;
}

static int encode_write(void *opaque, const uint8_t *bytes, int size) {
    if (size < 0) {
        return AVERROR(EINVAL);
    }
    return (encode_buf_write(opaque, bytes, (size_t)size) == ERR_OK) ? size : AVERROR(ENOSPC);
}

// Seeks within what was written (never past the end: no holes).
static int64_t encode_seek(void *opaque, int64_t offset, int whence) {
    EncodeBuf *buf = opaque;
    int64_t base = 0;
    switch (whence & ~AVSEEK_FORCE) {
    case AVSEEK_SIZE: return (int64_t)buf->len;
    case SEEK_SET:    base = 0; break;
    case SEEK_CUR:    base = (int64_t)buf->pos; break;
    case SEEK_END:    base = (int64_t)buf->len; break;
    default:          return AVERROR(EINVAL);
    }
    if (offset < -base || offset > (int64_t)buf->len - base) {
        return AVERROR(EINVAL);
    }
    buf->pos = (size_t)(base + offset);
    return (int64_t)buf->pos;
}

static ErrCode encode_open_codec(enum AVCodecID id, const EmoteCells *cells, bool needs_global_header,
                                 AVCodecContext **out_ctx) {
    const AVCodec *codec = avcodec_find_encoder(id);
    AVCodecContext *ctx = (codec != NULL) ? avcodec_alloc_context3(codec) : NULL;
    if (ctx == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    ctx->width = (int)cells->cell_w;
    ctx->height = (int)cells->cell_h;
    ctx->pix_fmt = AV_PIX_FMT_RGBA;
    ctx->time_base = (AVRational){1, 1000};
    ctx->compression_level = 9;  // Smallest output: these are tiny pictures.
    if (needs_global_header) {
        ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (avcodec_open2(ctx, codec, NULL) < 0) {
        avcodec_free_context(&ctx);
        return ERR_UNSUPPORTED_FORMAT;
    }
    *out_ctx = ctx;
    return ERR_OK;
}

// Cell `index` as an RGBA frame shown at `pts_ms` for its delay.
static AVFrame *encode_make_frame(const EmoteCells *cells, uint32_t index, int64_t pts_ms) {
    AVFrame *frame = av_frame_alloc();
    if (frame == NULL) {
        return NULL;
    }
    frame->format = AV_PIX_FMT_RGBA;
    frame->width = (int)cells->cell_w;
    frame->height = (int)cells->cell_h;
    if (av_frame_get_buffer(frame, 0) < 0) {
        av_frame_free(&frame);
        return NULL;
    }
    size_t row_bytes = (size_t)cells->cell_w * 4u;
    const uint8_t *cell = cells->cells + row_bytes * cells->cell_h * index;
    for (uint32_t y = 0; y < cells->cell_h; y++) {
        memcpy(frame->data[0] + (size_t)frame->linesize[0] * y, cell + row_bytes * y, row_bytes);
    }
    frame->pts = pts_ms;
    frame->duration = cells->delays_ms[index];
    return frame;
}

// A PNG encoder packet is a complete PNG file.
static ErrCode encode_still(const EmoteCells *cells, EncodeBuf *out) {
    AVCodecContext *ctx = NULL;
    AVFrame *frame = NULL;
    AVPacket *pkt = av_packet_alloc();
    ErrCode err = (pkt != NULL) ? encode_open_codec(AV_CODEC_ID_PNG, cells, false, &ctx) : ERR_OUT_OF_MEMORY;
    if (err == ERR_OK) {
        frame = encode_make_frame(cells, 0, 0);
        err = (frame != NULL && avcodec_send_frame(ctx, frame) >= 0 && avcodec_send_frame(ctx, NULL) >= 0)
                  ? ERR_OK
                  : ERR_UNSUPPORTED_FORMAT;
    }
    while (err == ERR_OK && avcodec_receive_packet(ctx, pkt) == 0) {
        err = encode_buf_write(out, pkt->data, (size_t)pkt->size);
        av_packet_unref(pkt);
    }
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    return err;
}

typedef struct {
    AVFormatContext *oc;
    AVCodecContext *ctx;
    AVIOContext *io;
    AVPacket *pkt;
} ApngWriter;

// Moves every packet the encoder has ready into the muxer.
static ErrCode apng_drain(ApngWriter *w) {
    for (;;) {
        int rc = avcodec_receive_packet(w->ctx, w->pkt);
        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
            return ERR_OK;
        }
        if (rc < 0) {
            return ERR_UNSUPPORTED_FORMAT;
        }
        w->pkt->stream_index = 0;
        av_packet_rescale_ts(w->pkt, w->ctx->time_base, w->oc->streams[0]->time_base);
        if (av_interleaved_write_frame(w->oc, w->pkt) < 0) {  // Takes the packet.
            return ERR_TOO_LARGE;
        }
    }
}

static ErrCode apng_open(ApngWriter *w, const EmoteCells *cells, EncodeBuf *out) {
    if (avformat_alloc_output_context2(&w->oc, NULL, "apng", NULL) < 0 || w->oc == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    uint8_t *io_buf = av_malloc(EMOTE_ENCODE_IO_BYTES);
    w->io = (io_buf != NULL) ? avio_alloc_context(io_buf, EMOTE_ENCODE_IO_BYTES, 1, out, NULL, encode_write, encode_seek)
                             : NULL;
    w->pkt = av_packet_alloc();
    if (w->io == NULL) {
        av_free(io_buf);  // Not owned by an AVIO context yet.
        return ERR_OUT_OF_MEMORY;
    }
    if (w->pkt == NULL) {
        return ERR_OUT_OF_MEMORY;  // apng_close frees the AVIO buffer.
    }
    w->oc->pb = w->io;  // Memory only: FFmpeg never opens a file here.
    bool needs_global_header = (w->oc->oformat->flags & AVFMT_GLOBALHEADER) != 0;
    ErrCode err = encode_open_codec(AV_CODEC_ID_APNG, cells, needs_global_header, &w->ctx);
    AVStream *stream = (err == ERR_OK) ? avformat_new_stream(w->oc, NULL) : NULL;
    if (stream == NULL || avcodec_parameters_from_context(stream->codecpar, w->ctx) < 0) {
        return (err != ERR_OK) ? err : ERR_OUT_OF_MEMORY;
    }
    stream->time_base = (AVRational){1, 1000};
    // Loop forever, and keep the last frame's own delay.
    av_opt_set_int(w->oc->priv_data, "plays", 0, 0);
    av_opt_set_q(w->oc->priv_data, "final_delay", (AVRational){cells->delays_ms[cells->count - 1u], 1000}, 0);
    return (avformat_write_header(w->oc, NULL) >= 0) ? ERR_OK : ERR_UNSUPPORTED_FORMAT;
}

static void apng_close(ApngWriter *w) {
    avcodec_free_context(&w->ctx);
    av_packet_free(&w->pkt);
    if (w->io != NULL) {
        av_freep(&w->io->buffer);
        avio_context_free(&w->io);
    }
    avformat_free_context(w->oc);  // Custom pb: not closed by FFmpeg.
    w->oc = NULL;
}

static ErrCode encode_animated(const EmoteCells *cells, EncodeBuf *out) {
    ApngWriter w = {0};
    ErrCode err = apng_open(&w, cells, out);
    int64_t pts_ms = 0;
    for (uint32_t i = 0; err == ERR_OK && i < cells->count; i++) {
        AVFrame *frame = encode_make_frame(cells, i, pts_ms);
        err = (frame != NULL && avcodec_send_frame(w.ctx, frame) >= 0) ? ERR_OK : ERR_UNSUPPORTED_FORMAT;
        av_frame_free(&frame);
        pts_ms += cells->delays_ms[i];
        if (err == ERR_OK) {
            err = apng_drain(&w);
        }
    }
    if (err == ERR_OK) {
        err = (avcodec_send_frame(w.ctx, NULL) >= 0) ? apng_drain(&w) : ERR_UNSUPPORTED_FORMAT;
    }
    if (err == ERR_OK && av_write_trailer(w.oc) < 0) {
        err = ERR_UNSUPPORTED_FORMAT;
    }
    if (err == ERR_OK) {
        avio_flush(w.io);
    }
    apng_close(&w);
    return err;
}

// Encodes the cells; *out_fits says whether the result can be uploaded.
static ErrCode encode_cells(const EmoteCells *cells, EncodeBuf *out, bool *out_fits) {
    encode_buf_reset(out);
    ErrCode err = (cells->count == 1) ? encode_still(cells, out) : encode_animated(cells, out);
    if (out->is_full) {
        err = ERR_OK;  // Just too big; a smaller try may fit.
    }
    *out_fits = err == ERR_OK && !out->is_full && out->len > 0 && out->len <= EMOTE_MAX_BYTES;
    return err;
}

// One size: encode, thinning the animation if allowed, until it fits.
static ErrCode prepare_at_side(ByteSlice source, uint32_t side, bool may_thin, EncodeBuf *out,
                               EmoteReject *out_reject, bool *out_fits) {
    EmoteCells cells = {0};
    ErrCode err = emote_decode_source(source, side, &cells, out_reject);
    *out_fits = false;
    while (err == ERR_OK) {
        err = encode_cells(&cells, out, out_fits);
        if (err != ERR_OK || *out_fits || !may_thin || cells.count <= EMOTE_MIN_FRAMES_TRIED) {
            break;
        }
        emote_cells_halve(&cells);
    }
    emote_cells_free(&cells);
    return err;
}

// The same check every receiving client makes, then a bigbuf copy.
static ErrCode prepare_finish(const EncodeBuf *buf, uint8_t **out_bytes, size_t *out_len) {
    MediaEmote check = {0};
    ErrCode err = media_decode_emote((ByteSlice){buf->data, buf->len}, EMOTE_DISPLAY_PX, &check);
    media_emote_free(&check);
    if (err != ERR_OK) {
        return ERR_INTEGRITY;  // Our own output refused: a bug, never uploaded.
    }
    uint8_t *bytes = bigbuf_alloc(buf->len);
    if (bytes == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(bytes, buf->data, buf->len);
    *out_bytes = bytes;
    *out_len = buf->len;
    return ERR_OK;
}

// Any RGBA picture as a PNG (avatars, Part 5): the still encoder above, on a
// one-cell view of the image.
ErrCode media_encode_png(const MediaImage *image, uint8_t **out_bytes, size_t *out_len) {
    if (image == NULL || image->pixels == NULL || out_bytes == NULL || out_len == NULL || image->width == 0 ||
        image->height == 0 || image->width > MEDIA_MAX_THUMB_SIDE || image->height > MEDIA_MAX_THUMB_SIDE) {
        return ERR_INVALID_ARG;
    }
    *out_bytes = NULL;
    *out_len = 0;
    EmoteCells view = {.cells = image->pixels, .cell_w = image->width, .cell_h = image->height, .count = 1};
    EncodeBuf buf = {0};
    ErrCode err = encode_still(&view, &buf);
    uint8_t *bytes = NULL;
    if (err == ERR_OK) {
        bytes = bigbuf_alloc(buf.len);
        err = (bytes != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    }
    if (err == ERR_OK) {
        memcpy(bytes, buf.data, buf.len);
        *out_bytes = bytes;
        *out_len = buf.len;
    }
    free(buf.data);
    buf.data = NULL;
    return err;
}

ErrCode media_prepare_emote(ByteSlice source, uint8_t **out_bytes, size_t *out_len, EmoteReject *out_reject) {
    if (out_bytes == NULL || out_len == NULL || out_reject == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_bytes = NULL;
    *out_len = 0;
    *out_reject = (EmoteReject){0};
    EncodeBuf buf = {0};
    bool fits = false;
    ErrCode err = ERR_OK;
    for (size_t i = 0; i < EMOTE_TRY_SIDE_COUNT && err == ERR_OK && !fits; i++) {
        bool is_last_side = i + 1u == EMOTE_TRY_SIDE_COUNT;  // Fewer frames only as a last resort.
        err = prepare_at_side(source, EMOTE_TRY_SIDES[i], is_last_side, &buf, out_reject, &fits);
    }
    if (err == ERR_OK && !fits) {
        out_reject->kind = EMOTE_REJECT_TOO_COMPLEX;
        err = ERR_TOO_LARGE;
    }
    if (err == ERR_OK) {
        err = prepare_finish(&buf, out_bytes, out_len);
    }
    free(buf.data);
    buf.data = NULL;
    return err;
}
