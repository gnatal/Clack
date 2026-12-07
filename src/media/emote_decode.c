// Custom emote decoding (Part 4): every frame of a small still or animated
// image, scaled into cells (one RGBA strip for display).
//
// Two sets of rules share one decoder:
//   * Emotes from the hub are hostile like any attachment. On top of the
//     ff_source hardening (memory-only input, demuxer/decoder whitelists,
//     pixel caps) they get much tighter limits, checked before any pixel
//     buffer is allocated: EMOTE_MAX_BYTES of input, EMOTE_MAX_SIDE pixels
//     per side (stream header AND every decoded frame) and EMOTE_MAX_FRAMES
//     frames. A GIF with thousands of frames is refused, not truncated, so
//     every client shows the same thing.
//   * An image the user picks to *add* an emote may be bigger (up to
//     EMOTE_MAX_SOURCE_* limits): it is scaled down and, past the frame cap,
//     thinned out, then re-encoded by emote_encode.c to fit the rules above.

#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/emoji_data.h"
#include "media/decode.h"
#include "media/emote_internal.h"
#include "media/ff_source.h"

_Static_assert(MEDIA_EMOTE_MAX_FRAMES == EMOTE_MAX_FRAMES, "frame caps must agree");
_Static_assert(EMOTE_MAX_SOURCE_SIDE <= FF_MAX_SOURCE_SIDE, "source side within FFmpeg's cap");

#define EMOTE_MIN_DELAY_MS 20u
#define EMOTE_DEFAULT_DELAY_MS 100u
#define EMOTE_MAX_DELAY_MS 10000u

typedef struct {
    uint32_t max_side;    // Stream header and every frame, in pixels.
    uint32_t max_frames;  // Source frames read before refusing.
    bool should_thin;     // Over MEDIA_EMOTE_MAX_FRAMES: thin out instead of refusing.
} EmoteRules;

static const EmoteRules EMOTE_RULES_HOSTILE = {EMOTE_MAX_SIDE, EMOTE_MAX_FRAMES, false};
static const EmoteRules EMOTE_RULES_SOURCE = {EMOTE_MAX_SOURCE_SIDE, EMOTE_MAX_SOURCE_FRAMES, true};

typedef struct {
    EmoteCells cells;
    const EmoteRules *rules;
    uint32_t stride;        // One source frame in `stride` is kept (1 until thinning).
    uint32_t source_index;  // Source frames seen so far.
    AVRational time_base;
    EmoteReject reject;
} EmoteDecoder;

void media_emote_free(MediaEmote *emote) {
    if (emote == NULL) {
        return;
    }
    bigbuf_free(emote->pixels);
    emote->pixels = NULL;
    emote->frame_count = 0;
}

void emote_cells_free(EmoteCells *cells) {
    if (cells == NULL) {
        return;
    }
    bigbuf_free(cells->cells);
    cells->cells = NULL;
    cells->count = 0;
}

static size_t emote_cell_bytes(const EmoteCells *cells) {
    return (size_t)cells->cell_w * cells->cell_h * 4u;  // <= 128 * 128 * 4.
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

// A frame that was dropped still takes its time: its delay goes to the
// frame shown before it.
static uint16_t emote_merge_delay(uint16_t a, uint16_t b) {
    uint32_t sum = (uint32_t)a + (uint32_t)b;
    return (sum > EMOTE_MAX_DELAY_MS) ? (uint16_t)EMOTE_MAX_DELAY_MS : (uint16_t)sum;
}

void emote_cells_halve(EmoteCells *cells) {
    size_t cell_bytes = emote_cell_bytes(cells);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < cells->count; i += 2u) {
        uint16_t delay = cells->delays_ms[i];
        if (i + 1u < cells->count) {
            delay = emote_merge_delay(delay, cells->delays_ms[i + 1u]);
        }
        if (kept != i) {
            memcpy(cells->cells + cell_bytes * kept, cells->cells + cell_bytes * i, cell_bytes);
        }
        cells->delays_ms[kept] = delay;
        kept++;
    }
    cells->count = kept;
}

static EmoteReject emote_reject_size(int width, int height) {
    EmoteReject reject = {.kind = EMOTE_REJECT_DIMENSIONS};
    reject.width = (width > 0) ? (uint32_t)width : 0u;
    reject.height = (height > 0) ? (uint32_t)height : 0u;
    return reject;
}

static bool emote_size_ok(const EmoteRules *rules, int width, int height) {
    return width > 0 && height > 0 && width <= (int)rules->max_side && height <= (int)rules->max_side &&
           ff_dimensions_ok(width, height);
}

// Scales one frame into cell `index` (up or down, aspect kept), centered on
// a transparent background.
static ErrCode emote_scale_into(EmoteCells *cells, uint32_t index, const AVFrame *frame) {
    uint32_t cw = cells->cell_w;
    uint32_t ch = cells->cell_h;
    uint64_t fw = (uint64_t)frame->width;
    uint64_t fh = (uint64_t)frame->height;
    uint32_t w = cw;
    uint32_t h = ch;
    if (fw * ch >= fh * cw) {
        h = (uint32_t)((fh * cw) / fw);
    } else {
        w = (uint32_t)((fw * ch) / fh);
    }
    w = (w == 0) ? 1u : w;
    h = (h == 0) ? 1u : h;
    // Area averaging when shrinking a big picture: bilinear would alias.
    int flags = ((uint64_t)w < fw) ? SWS_AREA : SWS_BILINEAR;
    struct SwsContext *sws = sws_getContext(frame->width, frame->height, (enum AVPixelFormat)frame->format,
                                            (int)w, (int)h, AV_PIX_FMT_RGBA, flags, NULL, NULL, NULL);
    if (sws == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    uint8_t *cell = cells->cells + emote_cell_bytes(cells) * index;
    memset(cell, 0, emote_cell_bytes(cells));  // Margins stay transparent.
    size_t offset = ((size_t)((ch - h) / 2u) * cw + (size_t)((cw - w) / 2u)) * 4u;
    uint8_t *dst[4] = {cell + offset, NULL, NULL, NULL};
    int dst_pitch[4] = {(int)(cw * 4u), 0, 0, 0};
    int rows = sws_scale(sws, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height, dst,
                         dst_pitch);
    sws_freeContext(sws);
    return (rows > 0) ? ERR_OK : ERR_UNSUPPORTED_FORMAT;
}

// Keeps one source frame in `stride`. When the cells are full, either
// refuses (hostile rules) or halves them and doubles the stride, so the
// kept frames stay evenly spread over the whole animation.
static ErrCode emote_store_frame(EmoteDecoder *dec, const AVFrame *frame) {
    if (!emote_size_ok(dec->rules, frame->width, frame->height)) {
        dec->reject = emote_reject_size(frame->width, frame->height);
        return ERR_TOO_LARGE;
    }
    uint32_t index = dec->source_index++;
    if (dec->source_index > dec->rules->max_frames) {
        dec->reject.kind = EMOTE_REJECT_FRAMES;
        return ERR_TOO_LARGE;
    }
    EmoteCells *cells = &dec->cells;
    uint16_t delay = emote_delay_ms(frame, dec->time_base);
    if (index % dec->stride == 0 && cells->count == MEDIA_EMOTE_MAX_FRAMES) {
        if (!dec->rules->should_thin) {
            dec->reject.kind = EMOTE_REJECT_FRAMES;
            return ERR_TOO_LARGE;
        }
        emote_cells_halve(cells);
        dec->stride *= 2u;
    }
    if (index % dec->stride != 0) {
        // Frame 0 is always kept, so there is a previous cell.
        cells->delays_ms[cells->count - 1u] = emote_merge_delay(cells->delays_ms[cells->count - 1u], delay);
        return ERR_OK;
    }
    ErrCode err = emote_scale_into(cells, cells->count, frame);
    if (err == ERR_OK) {
        cells->delays_ms[cells->count] = delay;
        cells->count++;
    }
    return err;
}

// Feeds packets and collects frames until the input ends.
static ErrCode emote_decode_all(AVFormatContext *fmt, AVCodecContext *ctx, int stream, EmoteDecoder *dec) {
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    ErrCode err = (pkt != NULL && frame != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    bool is_draining = false;
    // Frames plus a margin for headers and side data.
    uint32_t max_packets = dec->rules->max_frames * 4u + 16u;
    for (uint32_t packets = 0; err == ERR_OK && packets < max_packets;) {
        int rc = avcodec_receive_frame(ctx, frame);
        if (rc == 0) {
            err = emote_store_frame(dec, frame);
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
    if (err == ERR_OK && dec->cells.count == 0) {
        err = ERR_UNSUPPORTED_FORMAT;
    }
    return err;
}

static ErrCode emote_open_stream(FfSource *src, EmoteDecoder *dec, int *out_stream, AVCodecContext **out_ctx) {
    AVFormatContext *fmt = ff_source_format(src);
    int stream = ff_find_video_stream(fmt);
    if (stream < 0) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    const AVCodecParameters *par = fmt->streams[stream]->codecpar;
    if (!emote_size_ok(dec->rules, par->width, par->height)) {
        dec->reject = emote_reject_size(par->width, par->height);
        return ERR_TOO_LARGE;  // Before the decoder allocates anything.
    }
    dec->time_base = fmt->streams[stream]->time_base;
    *out_stream = stream;
    return ff_open_decoder(fmt->streams[stream], 1, out_ctx);
}

// Cell size: a square of `side` (display: every emote the same box), or the
// picture fitted inside it without upscaling (source: no wasted margins).
static void emote_pick_cell_size(EmoteDecoder *dec, const AVCodecParameters *par, uint32_t side, bool is_square) {
    if (is_square) {
        dec->cells.cell_w = side;
        dec->cells.cell_h = side;
        return;
    }
    media_fit_size((uint32_t)par->width, (uint32_t)par->height, side, &dec->cells.cell_w, &dec->cells.cell_h);
}

static ErrCode emote_decode(ByteSlice data, const EmoteRules *rules, uint32_t side, bool is_square,
                            EmoteCells *out_cells, EmoteReject *out_reject) {
    EmoteDecoder dec = {.rules = rules, .stride = 1};
    FfSource *src = NULL;
    AVCodecContext *ctx = NULL;
    int stream = -1;
    ErrCode err = ff_source_open(data, &src);
    if (err == ERR_OK) {
        err = emote_open_stream(src, &dec, &stream, &ctx);
    }
    if (err == ERR_OK) {
        emote_pick_cell_size(&dec, ff_source_format(src)->streams[stream]->codecpar, side, is_square);
        // Cells are at most 128 x 128 and 64 of them: 4 MiB, no overflow.
        dec.cells.cells = bigbuf_alloc(emote_cell_bytes(&dec.cells) * MEDIA_EMOTE_MAX_FRAMES);
        err = (dec.cells.cells != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    }
    if (err == ERR_OK) {
        err = emote_decode_all(ff_source_format(src), ctx, stream, &dec);
    }
    avcodec_free_context(&ctx);
    ff_source_close(&src);
    if (err == ERR_UNSUPPORTED_FORMAT && dec.reject.kind == EMOTE_REJECT_NONE) {
        dec.reject.kind = EMOTE_REJECT_FORMAT;
    }
    *out_reject = dec.reject;
    if (err != ERR_OK) {
        emote_cells_free(&dec.cells);
        return err;
    }
    *out_cells = dec.cells;
    return ERR_OK;
}

// Copies the (square) cells side by side into the display strip.
static ErrCode emote_build_strip(const EmoteCells *cells, MediaEmote *out) {
    uint32_t px = cells->cell_w;
    size_t row_bytes = (size_t)px * 4u;
    size_t strip_pitch = row_bytes * cells->count;
    uint8_t *strip = bigbuf_alloc(strip_pitch * px);
    if (strip == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    for (uint32_t f = 0; f < cells->count; f++) {
        const uint8_t *cell = cells->cells + row_bytes * px * f;
        for (uint32_t y = 0; y < px; y++) {
            memcpy(strip + y * strip_pitch + f * row_bytes, cell + y * row_bytes, row_bytes);
        }
    }
    out->pixels = strip;
    out->frame_px = px;
    out->frame_count = cells->count;
    memcpy(out->delays_ms, cells->delays_ms, sizeof(out->delays_ms));
    return ERR_OK;
}

ErrCode media_decode_emote(ByteSlice data, uint32_t frame_px, MediaEmote *out_emote) {
    if (out_emote == NULL || data.ptr == NULL || frame_px == 0 || frame_px > EMOTE_MAX_SIDE) {
        return ERR_INVALID_ARG;
    }
    *out_emote = (MediaEmote){0};
    if (data.len == 0 || data.len > EMOTE_MAX_BYTES) {
        out_emote->reject.kind = EMOTE_REJECT_FILE_SIZE;
        return ERR_TOO_LARGE;
    }
    EmoteCells cells = {0};
    ErrCode err = emote_decode(data, &EMOTE_RULES_HOSTILE, frame_px, true, &cells, &out_emote->reject);
    if (err == ERR_OK) {
        err = emote_build_strip(&cells, out_emote);
    }
    emote_cells_free(&cells);
    return err;
}

ErrCode emote_decode_source(ByteSlice data, uint32_t max_side, EmoteCells *out_cells, EmoteReject *out_reject) {
    *out_reject = (EmoteReject){0};
    if (data.ptr == NULL || max_side == 0 || max_side > EMOTE_MAX_SIDE) {
        return ERR_INVALID_ARG;
    }
    if (data.len == 0 || data.len > EMOTE_MAX_SOURCE_BYTES) {
        out_reject->kind = EMOTE_REJECT_FILE_SIZE;
        return ERR_TOO_LARGE;
    }
    return emote_decode(data, &EMOTE_RULES_SOURCE, max_side, false, out_cells, out_reject);
}
