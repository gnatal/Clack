#include "media/player.h"

#include <SDL3/SDL.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "media/decode.h"
#include "media/ff_source.h"

#define PLAYER_SLOTS          4
#define PLAYER_RATE           48000
#define PLAYER_BYTES_PER_SAMPLE 4  // S16 stereo.
#define PLAYER_AUDIO_AHEAD_MS 500u
// Below this much queued audio, video that blocks the demuxer is decoded
// and thrown away (frame drop) so the sound keeps going.
#define PLAYER_AUDIO_LOW_MS   100u
// Compressed packets read ahead per stream. Containers interleave audio and
// video in chunks (a second or more apart is common), so reaching the next
// audio packet can mean reading many video packets first. Packets are small
// and the whole file is at most 25 MB, so this costs little memory.
#define PLAYER_MAX_PACKETS    4096
#define PLAYER_IDLE_WAIT_MS   10
// One decoded audio frame never legitimately converts to more than this.
#define PLAYER_MAX_OUT_SAMPLES (PLAYER_RATE * 2)

typedef enum {
    SLOT_FREE,
    SLOT_FILLING,  // Decoder thread is writing it (outside the lock).
    SLOT_READY,    // Decoded, waiting for its time.
    SLOT_SHOWN,    // Handed to the UI: never written until replaced.
} SlotState;

typedef struct {
    SlotState state;
    uint32_t pts_ms;
    uint8_t *pixels;  // I420, PlayerShared.width x height.
} PictureSlot;

// FIFO of compressed packets for one stream (decoder thread only).
typedef struct {
    AVPacket *items[PLAYER_MAX_PACKETS];
    size_t head;
    size_t count;
} PacketQueue;

struct MediaPlayer {
    uint8_t *bytes;  // The file (owned); FFmpeg reads it in place.
    size_t len;
    uint32_t max_side;  // Output picture bound, <= MEDIA_PLAYER_MAX_SIDE.
    pthread_t thread;
    bool has_thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    SDL_AudioStream *audio;  // SDL streams are thread-safe; NULL = silent.

    // --- Guarded by lock ---
    bool should_stop;
    MediaPlayerState state;
    ErrCode error;
    bool has_video;
    bool is_paused;
    bool use_audio_clock;
    bool audio_eof;
    bool video_eof;
    bool needs_first_frame;  // Show a picture even before its time (open, seek).
    uint32_t width;
    uint32_t height;
    uint32_t duration_ms;
    uint32_t seek_target_ms;
    uint32_t seek_gen;
    uint32_t applied_seek_gen;
    uint32_t audio_base_ms;   // Position of the first sample written since the last reset.
    uint64_t audio_written;   // Samples (per channel) written since then.
    uint32_t wall_base_ms;
    uint64_t wall_start_ns;
    PictureSlot slots[PLAYER_SLOTS];

    // --- Decoder thread only ---
    FfSource *src;
    AVCodecContext *vctx;
    AVCodecContext *actx;
    int vstream;
    int astream;
    struct SwsContext *sws;
    SwrContext *swr;
    AVPacket *pkt;
    AVFrame *frame;
    uint8_t *audio_buf;
    size_t audio_buf_cap;
    uint32_t skip_until_ms;
    bool demux_eof;
    bool is_audio_flushed;  // End of input sent to the audio decoder.
    bool is_video_flushed;
    PacketQueue audio_packets;
    PacketQueue video_packets;
};

// ===========================================================================
// Clock (lock held)
// ===========================================================================

static uint64_t player_queued_samples(const MediaPlayer *p) {
    int queued = (p->audio != NULL) ? SDL_GetAudioStreamQueued(p->audio) : 0;
    return (queued > 0) ? (uint64_t)queued / PLAYER_BYTES_PER_SAMPLE : 0;
}

static uint32_t player_clock_locked(const MediaPlayer *p) {
    if (p->seek_gen != p->applied_seek_gen) {
        return p->seek_target_ms;  // Scrubbing feels immediate.
    }
    if (p->use_audio_clock) {
        uint64_t queued = player_queued_samples(p);
        uint64_t played = (p->audio_written > queued) ? p->audio_written - queued : 0;
        return p->audio_base_ms + (uint32_t)(played * 1000u / PLAYER_RATE);
    }
    if (p->is_paused) {
        return p->wall_base_ms;
    }
    return p->wall_base_ms + (uint32_t)((SDL_GetTicksNS() - p->wall_start_ns) / 1000000u);
}

// Audio shorter than the video: keep time with the wall clock afterwards.
static void player_maybe_leave_audio_clock(MediaPlayer *p) {
    if (p->use_audio_clock && p->audio_eof && player_queued_samples(p) == 0) {
        p->wall_base_ms = player_clock_locked(p);
        p->wall_start_ns = SDL_GetTicksNS();
        p->use_audio_clock = false;
    }
}

// ===========================================================================
// Opening (decoder thread)
// ===========================================================================

static ErrCode player_open_audio(MediaPlayer *p) {
    AVCodecContext *ctx = p->actx;
    if (ctx->ch_layout.nb_channels <= 0 || ctx->sample_rate <= 0) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&p->swr, &stereo, AV_SAMPLE_FMT_S16, PLAYER_RATE, &ctx->ch_layout,
                            ctx->sample_fmt, ctx->sample_rate, 0, NULL) < 0 ||
        swr_init(p->swr) < 0) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
    SDL_AudioSpec spec = {.format = SDL_AUDIO_S16, .channels = 2, .freq = PLAYER_RATE};
    p->audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (p->audio == NULL) {
        LOG_WARN("no audio output: %s", SDL_GetError());
        return ERR_IO;
    }
    return ERR_OK;  // The device starts paused; see player_publish_ready.
}

static void player_drop_audio(MediaPlayer *p) {
    avcodec_free_context(&p->actx);
    swr_free(&p->swr);
    p->astream = -1;
}

static ErrCode player_open_video(MediaPlayer *p, uint32_t *out_w, uint32_t *out_h) {
    const AVCodecParameters *par = ff_source_format(p->src)->streams[p->vstream]->codecpar;
    // One thread: frame threading keeps a set of reference pictures per
    // thread, and pictures are small enough here for one core to keep up.
    ErrCode err = ff_open_decoder(ff_source_format(p->src)->streams[p->vstream], 1, &p->vctx);
    if (err != ERR_OK) {
        return err;
    }
    uint32_t w = 0;
    uint32_t h = 0;
    media_fit_size((uint32_t)par->width, (uint32_t)par->height, p->max_side, &w, &h);
    w = (w < 2u) ? 2u : (w & ~1u);  // I420 needs even sides.
    h = (h < 2u) ? 2u : (h & ~1u);
    size_t bytes = (size_t)w * h + 2u * ((size_t)(w / 2u) * (h / 2u));  // w, h <= 1280.
    for (int i = 0; i < PLAYER_SLOTS; i++) {
        p->slots[i].pixels = bigbuf_alloc(bytes);
        if (p->slots[i].pixels == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
    }
    *out_w = w;
    *out_h = h;
    return ERR_OK;
}

static ErrCode player_open_streams(MediaPlayer *p, uint32_t *out_w, uint32_t *out_h) {
    ErrCode err = ff_source_open((ByteSlice){p->bytes, p->len}, &p->src);
    if (err != ERR_OK) {
        return err;
    }
    AVFormatContext *fmt = ff_source_format(p->src);
    p->vstream = ff_find_video_stream(fmt);
    p->astream = ff_find_audio_stream(fmt);
    if (p->vstream >= 0 && player_open_video(p, out_w, out_h) != ERR_OK) {
        avcodec_free_context(&p->vctx);
        p->vstream = -1;  // Still worth playing the sound.
    }
    if (p->astream >= 0) {
        err = ff_open_decoder(fmt->streams[p->astream], 1, &p->actx);
        if (err != ERR_OK || player_open_audio(p) != ERR_OK) {
            player_drop_audio(p);
        }
    }
    if (p->vctx == NULL && p->actx == NULL) {
        return (err != ERR_OK) ? err : ERR_UNSUPPORTED_FORMAT;
    }
    p->pkt = av_packet_alloc();
    p->frame = av_frame_alloc();
    return (p->pkt != NULL && p->frame != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
}

static void player_publish_ready(MediaPlayer *p, ErrCode err, uint32_t w, uint32_t h) {
    pthread_mutex_lock(&p->lock);
    if (err != ERR_OK) {
        p->state = MEDIA_PLAYER_FAILED;
        p->error = err;
    } else {
        p->state = MEDIA_PLAYER_PLAYING;
        p->has_video = p->vctx != NULL;
        p->width = w;
        p->height = h;
        p->duration_ms = ff_duration_ms(ff_source_format(p->src));
        p->use_audio_clock = p->actx != NULL;
        p->audio_eof = p->actx == NULL;
        p->video_eof = p->vctx == NULL;
        p->wall_start_ns = SDL_GetTicksNS();
        if (p->audio != NULL && !p->is_paused) {
            SDL_ResumeAudioStreamDevice(p->audio);
        }
    }
    pthread_mutex_unlock(&p->lock);
}

// ===========================================================================
// Decoding (decoder thread)
// ===========================================================================

static uint32_t player_frame_ms(const AVFrame *frame, AVRational time_base) {
    int64_t ts = frame->best_effort_timestamp;
    if (ts == AV_NOPTS_VALUE) {
        return 0;
    }
    int64_t ms = av_rescale_q(ts, time_base, (AVRational){1, 1000});
    return (ms <= 0) ? 0u : (ms > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)ms);
}

static bool player_grow_audio_buf(MediaPlayer *p, size_t bytes) {
    if (bytes <= p->audio_buf_cap) {
        return true;
    }
    uint8_t *grown = realloc(p->audio_buf, bytes);
    if (grown == NULL) {
        return false;
    }
    p->audio_buf = grown;
    p->audio_buf_cap = bytes;
    return true;
}

static void player_push_audio(MediaPlayer *p, const AVFrame *frame) {
    AVRational tb = ff_source_format(p->src)->streams[p->astream]->time_base;
    uint32_t pts = player_frame_ms(frame, tb);
    uint32_t dur = (frame->sample_rate > 0) ? (uint32_t)((int64_t)frame->nb_samples * 1000 / frame->sample_rate) : 0;
    if (pts + dur < p->skip_until_ms) {
        return;  // Before the seek target.
    }
    int max_out = swr_get_out_samples(p->swr, frame->nb_samples);
    if (max_out <= 0 || max_out > PLAYER_MAX_OUT_SAMPLES ||
        !player_grow_audio_buf(p, (size_t)max_out * PLAYER_BYTES_PER_SAMPLE)) {
        return;
    }
    uint8_t *out[1] = {p->audio_buf};
    int n = swr_convert(p->swr, out, max_out, (const uint8_t *const *)frame->extended_data, frame->nb_samples);
    if (n <= 0) {
        return;
    }
    SDL_PutAudioStreamData(p->audio, p->audio_buf, n * PLAYER_BYTES_PER_SAMPLE);
    pthread_mutex_lock(&p->lock);
    p->audio_written += (uint64_t)n;
    pthread_mutex_unlock(&p->lock);
}

// ---------------------------------------------------------------------------
// Packet queues
// ---------------------------------------------------------------------------

static bool packet_queue_push(PacketQueue *q, AVPacket *pkt) {
    if (q->count >= PLAYER_MAX_PACKETS) {
        return false;
    }
    AVPacket *copy = av_packet_alloc();
    if (copy == NULL) {
        return false;
    }
    av_packet_move_ref(copy, pkt);
    q->items[(q->head + q->count) % PLAYER_MAX_PACKETS] = copy;
    q->count++;
    return true;
}

// Caller frees the packet (av_packet_free).
static AVPacket *packet_queue_pop(PacketQueue *q) {
    if (q->count == 0) {
        return NULL;
    }
    AVPacket *pkt = q->items[q->head];
    q->items[q->head] = NULL;
    q->head = (q->head + 1u) % PLAYER_MAX_PACKETS;
    q->count--;
    return pkt;
}

static void packet_queue_clear(PacketQueue *q) {
    AVPacket *pkt = NULL;
    while ((pkt = packet_queue_pop(q)) != NULL) {
        av_packet_free(&pkt);
    }
    q->head = 0;
}

// ---------------------------------------------------------------------------
// Decoding
// ---------------------------------------------------------------------------

static bool player_has_free_slot(MediaPlayer *p) {
    bool has_free = false;
    pthread_mutex_lock(&p->lock);
    for (int i = 0; i < PLAYER_SLOTS; i++) {
        has_free |= p->slots[i].state == SLOT_FREE;
    }
    pthread_mutex_unlock(&p->lock);
    return has_free;
}

static uint64_t player_queued_audio_ms(MediaPlayer *p) {
    return player_queued_samples(p) * 1000u / PLAYER_RATE;
}

// Writes one picture into a free slot. Only called when a slot is free:
// a picture that is decoded is never thrown away to make room.
static void player_push_video(MediaPlayer *p, const AVFrame *frame) {
    AVRational tb = ff_source_format(p->src)->streams[p->vstream]->time_base;
    uint32_t pts = player_frame_ms(frame, tb);
    if (pts < p->skip_until_ms || !ff_dimensions_ok(frame->width, frame->height)) {
        return;
    }
    pthread_mutex_lock(&p->lock);
    int w = (int)p->width;
    int h = (int)p->height;
    PictureSlot *slot = NULL;
    for (int i = 0; i < PLAYER_SLOTS && slot == NULL; i++) {
        slot = (p->slots[i].state == SLOT_FREE) ? &p->slots[i] : NULL;
    }
    if (slot != NULL) {
        slot->state = SLOT_FILLING;
    }
    pthread_mutex_unlock(&p->lock);
    if (slot == NULL) {
        return;
    }
    p->sws = sws_getCachedContext(p->sws, frame->width, frame->height, (enum AVPixelFormat)frame->format, w, h,
                                  AV_PIX_FMT_YUV420P, SWS_BILINEAR, NULL, NULL, NULL);
    bool is_ok = false;
    if (p->sws != NULL) {
        uint8_t *dst[4] = {slot->pixels, slot->pixels + (size_t)w * (size_t)h,
                           slot->pixels + (size_t)w * (size_t)h + (size_t)(w / 2) * (size_t)(h / 2), NULL};
        int pitch[4] = {w, w / 2, w / 2, 0};
        is_ok = sws_scale(p->sws, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height, dst,
                          pitch) > 0;
    }
    pthread_mutex_lock(&p->lock);
    slot->pts_ms = pts;
    slot->state = is_ok ? SLOT_READY : SLOT_FREE;
    pthread_mutex_unlock(&p->lock);
}

static void player_mark_eof(MediaPlayer *p, bool is_audio) {
    pthread_mutex_lock(&p->lock);
    if (is_audio) {
        p->audio_eof = true;
    } else {
        p->video_eof = true;
    }
    pthread_mutex_unlock(&p->lock);
}

// Decodes one queued audio packet (or flushes at the end) while less than
// PLAYER_AUDIO_AHEAD_MS is waiting in the device queue.
static bool player_feed_audio(MediaPlayer *p) {
    if (p->actx == NULL || p->is_audio_flushed || player_queued_audio_ms(p) >= PLAYER_AUDIO_AHEAD_MS) {
        return false;
    }
    AVPacket *pkt = packet_queue_pop(&p->audio_packets);
    bool is_flush = pkt == NULL;
    if (is_flush && !p->demux_eof) {
        return false;  // Waiting for the demuxer.
    }
    avcodec_send_packet(p->actx, pkt);  // NULL = end of input. Bad packets are skipped.
    av_packet_free(&pkt);
    while (avcodec_receive_frame(p->actx, p->frame) == 0) {
        player_push_audio(p, p->frame);
        av_frame_unref(p->frame);
    }
    if (is_flush) {
        p->is_audio_flushed = true;
        SDL_FlushAudioStream(p->audio);
        player_mark_eof(p, true);
    }
    return true;
}

// Fills free picture slots, feeding the decoder queued packets as it asks.
static bool player_feed_video(MediaPlayer *p) {
    bool did_work = false;
    while (p->vctx != NULL && player_has_free_slot(p)) {
        int rc = avcodec_receive_frame(p->vctx, p->frame);
        if (rc == 0) {
            player_push_video(p, p->frame);
            av_frame_unref(p->frame);
            did_work = true;
            continue;
        }
        if (rc != AVERROR(EAGAIN)) {
            player_mark_eof(p, false);  // AVERROR_EOF after the flush, or a dead decoder.
            return did_work;
        }
        AVPacket *pkt = packet_queue_pop(&p->video_packets);
        if (pkt == NULL && (!p->demux_eof || p->is_video_flushed)) {
            return did_work;  // Waiting for the demuxer.
        }
        p->is_video_flushed |= pkt == NULL;
        avcodec_send_packet(p->vctx, pkt);
        av_packet_free(&pkt);
        did_work = true;
    }
    return did_work;
}

// The video queue is full but audio is about to run dry: decode the oldest
// video packet and drop its pictures, so the demuxer can reach more audio.
static void player_drop_video_packet(MediaPlayer *p) {
    AVPacket *pkt = packet_queue_pop(&p->video_packets);
    avcodec_send_packet(p->vctx, pkt);
    av_packet_free(&pkt);
    while (avcodec_receive_frame(p->vctx, p->frame) == 0) {
        av_frame_unref(p->frame);
    }
}

// Reads one packet into its stream's queue when a decoder is waiting for one.
static bool player_demux(MediaPlayer *p) {
    if (p->demux_eof) {
        return false;
    }
    bool audio_waits = p->actx != NULL && !p->is_audio_flushed && p->audio_packets.count == 0 &&
                       player_queued_audio_ms(p) < PLAYER_AUDIO_AHEAD_MS;
    bool video_waits = p->vctx != NULL && p->video_packets.count == 0 && player_has_free_slot(p);
    if (!audio_waits && !video_waits) {
        return false;
    }
    bool is_full = p->audio_packets.count >= PLAYER_MAX_PACKETS || p->video_packets.count >= PLAYER_MAX_PACKETS;
    if (is_full) {
        if (audio_waits && p->video_packets.count >= PLAYER_MAX_PACKETS &&
            player_queued_audio_ms(p) < PLAYER_AUDIO_LOW_MS) {
            player_drop_video_packet(p);
            return true;
        }
        return false;  // Let playback catch up first.
    }
    if (av_read_frame(ff_source_format(p->src), p->pkt) < 0) {
        p->demux_eof = true;  // End of file, or a broken file: play what we have.
        return true;
    }
    if (p->actx != NULL && p->pkt->stream_index == p->astream) {
        packet_queue_push(&p->audio_packets, p->pkt);
    } else if (p->vctx != NULL && p->pkt->stream_index == p->vstream) {
        packet_queue_push(&p->video_packets, p->pkt);
    }
    av_packet_unref(p->pkt);  // No-op after a successful push (the ref moved).
    return true;
}

static void player_apply_seek(MediaPlayer *p, uint32_t target, uint32_t gen) {
    int64_t ts = (int64_t)target * (AV_TIME_BASE / 1000);
    av_seek_frame(ff_source_format(p->src), -1, ts, AVSEEK_FLAG_BACKWARD);
    if (p->vctx != NULL) {
        avcodec_flush_buffers(p->vctx);
    }
    if (p->actx != NULL) {
        avcodec_flush_buffers(p->actx);
        SDL_ClearAudioStream(p->audio);
    }
    packet_queue_clear(&p->audio_packets);
    packet_queue_clear(&p->video_packets);
    p->demux_eof = false;
    p->is_audio_flushed = false;
    p->is_video_flushed = false;
    p->skip_until_ms = target;
    pthread_mutex_lock(&p->lock);
    for (int i = 0; i < PLAYER_SLOTS; i++) {
        if (p->slots[i].state == SLOT_READY) {
            p->slots[i].state = SLOT_FREE;
        }
    }
    p->audio_base_ms = target;
    p->audio_written = 0;
    p->wall_base_ms = target;
    p->wall_start_ns = SDL_GetTicksNS();
    p->use_audio_clock = p->actx != NULL;
    p->audio_eof = p->actx == NULL;
    p->video_eof = p->vctx == NULL;
    p->needs_first_frame = true;
    p->applied_seek_gen = gen;
    pthread_mutex_unlock(&p->lock);
}

static void player_wait_locked(MediaPlayer *p) {
    struct timespec until = {0};
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += PLAYER_IDLE_WAIT_MS * 1000000L;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec += 1;
        until.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(&p->cond, &p->lock, &until);
}

static void *player_thread_main(void *arg) {
    MediaPlayer *p = arg;
    uint32_t w = 0;
    uint32_t h = 0;
    ErrCode err = player_open_streams(p, &w, &h);
    player_publish_ready(p, err, w, h);
    while (err == ERR_OK) {
        pthread_mutex_lock(&p->lock);
        if (p->should_stop) {
            pthread_mutex_unlock(&p->lock);
            break;
        }
        uint32_t gen = p->seek_gen;
        uint32_t target = p->seek_target_ms;
        bool has_seek = gen != p->applied_seek_gen;
        pthread_mutex_unlock(&p->lock);
        if (has_seek) {
            player_apply_seek(p, target, gen);
            continue;
        }
        bool did_work = player_feed_audio(p);
        did_work |= player_feed_video(p);
        did_work |= player_demux(p);
        if (!did_work) {
            // Buffers are full (or the file is done): sleep until the UI
            // frees a picture slot, a seek or stop arrives, or audio drains.
            pthread_mutex_lock(&p->lock);
            if (!p->should_stop && p->seek_gen == p->applied_seek_gen) {
                player_wait_locked(p);
            }
            pthread_mutex_unlock(&p->lock);
        }
    }
    return NULL;
}

// ===========================================================================
// Public API (UI thread)
// ===========================================================================

ErrCode media_player_open(uint8_t **bytes, size_t len, uint32_t max_side, bool start_paused,
                          MediaPlayer **out_player) {
    if (bytes == NULL || *bytes == NULL || len == 0 || out_player == NULL) {
        return ERR_INVALID_ARG;
    }
    if (max_side < 2u || max_side > MEDIA_PLAYER_MAX_SIDE) {
        max_side = MEDIA_PLAYER_MAX_SIDE;
    }
    MediaPlayer *p = calloc(1, sizeof(*p));
    if (p == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (pthread_mutex_init(&p->lock, NULL) != 0) {
        free(p);
        return ERR_THREAD;
    }
    if (pthread_cond_init(&p->cond, NULL) != 0) {
        pthread_mutex_destroy(&p->lock);
        free(p);
        return ERR_THREAD;
    }
    p->bytes = *bytes;
    p->len = len;
    p->max_side = max_side;
    p->vstream = -1;
    p->astream = -1;
    p->state = MEDIA_PLAYER_LOADING;
    p->is_paused = start_paused;
    p->needs_first_frame = true;
    if (pthread_create(&p->thread, NULL, player_thread_main, p) != 0) {
        p->bytes = NULL;  // Still the caller's.
        media_player_close(&p);
        return ERR_THREAD;
    }
    p->has_thread = true;
    *bytes = NULL;
    *out_player = p;
    return ERR_OK;
}

void media_player_close(MediaPlayer **player) {
    if (player == NULL || *player == NULL) {
        return;
    }
    MediaPlayer *p = *player;
    if (p->has_thread) {
        pthread_mutex_lock(&p->lock);
        p->should_stop = true;
        pthread_cond_signal(&p->cond);
        pthread_mutex_unlock(&p->lock);
        pthread_join(p->thread, NULL);
    }
    SDL_DestroyAudioStream(p->audio);  // NULL-safe; also closes the device.
    packet_queue_clear(&p->audio_packets);
    packet_queue_clear(&p->video_packets);
    av_packet_free(&p->pkt);
    av_frame_free(&p->frame);
    sws_freeContext(p->sws);
    swr_free(&p->swr);
    avcodec_free_context(&p->vctx);
    avcodec_free_context(&p->actx);
    ff_source_close(&p->src);
    for (int i = 0; i < PLAYER_SLOTS; i++) {
        bigbuf_free(p->slots[i].pixels);
    }
    free(p->audio_buf);
    bigbuf_free(p->bytes);
    pthread_cond_destroy(&p->cond);
    pthread_mutex_destroy(&p->lock);
    free(p);
    *player = NULL;
}

static void player_set_paused_locked(MediaPlayer *p, bool is_paused) {
    if (p->is_paused == is_paused) {
        return;
    }
    if (!p->use_audio_clock) {
        if (is_paused) {
            p->wall_base_ms = player_clock_locked(p);
        } else {
            p->wall_start_ns = SDL_GetTicksNS();
        }
    }
    p->is_paused = is_paused;
    if (p->audio != NULL) {
        if (is_paused) {
            SDL_PauseAudioStreamDevice(p->audio);
        } else {
            SDL_ResumeAudioStreamDevice(p->audio);
        }
    }
}

void media_player_set_paused(MediaPlayer *player, bool is_paused) {
    if (player == NULL) {
        return;
    }
    pthread_mutex_lock(&player->lock);
    player_set_paused_locked(player, is_paused);
    pthread_mutex_unlock(&player->lock);
}

static void player_seek_locked(MediaPlayer *p, uint32_t position_ms) {
    if (p->duration_ms > 0 && position_ms > p->duration_ms) {
        position_ms = p->duration_ms;
    }
    p->seek_target_ms = position_ms;
    p->seek_gen++;
    if (p->state == MEDIA_PLAYER_ENDED) {
        p->state = MEDIA_PLAYER_PLAYING;
    }
    pthread_cond_signal(&p->cond);
}

void media_player_seek(MediaPlayer *player, uint32_t position_ms) {
    if (player == NULL) {
        return;
    }
    pthread_mutex_lock(&player->lock);
    if (player->state == MEDIA_PLAYER_PLAYING || player->state == MEDIA_PLAYER_ENDED) {
        player_seek_locked(player, position_ms);
    }
    pthread_mutex_unlock(&player->lock);
}

void media_player_toggle_pause(MediaPlayer *player) {
    if (player == NULL) {
        return;
    }
    pthread_mutex_lock(&player->lock);
    if (player->state == MEDIA_PLAYER_ENDED) {
        player_seek_locked(player, 0);
        player_set_paused_locked(player, false);
    } else {
        player_set_paused_locked(player, !player->is_paused);
    }
    pthread_mutex_unlock(&player->lock);
}

// Shows the latest picture that is due, freeing the ones it supersedes.
static bool player_pick_frame_locked(MediaPlayer *p, uint32_t clock_ms) {
    PictureSlot *due = NULL;
    PictureSlot *earliest = NULL;
    for (int i = 0; i < PLAYER_SLOTS; i++) {
        PictureSlot *slot = &p->slots[i];
        if (slot->state != SLOT_READY) {
            continue;
        }
        if (slot->pts_ms <= clock_ms && (due == NULL || slot->pts_ms > due->pts_ms)) {
            due = slot;
        }
        if (earliest == NULL || slot->pts_ms < earliest->pts_ms) {
            earliest = slot;
        }
    }
    if (due == NULL && p->needs_first_frame) {
        due = earliest;
    }
    if (due == NULL) {
        return false;
    }
    for (int i = 0; i < PLAYER_SLOTS; i++) {
        PictureSlot *slot = &p->slots[i];
        bool is_stale = slot->state == SLOT_READY && slot->pts_ms < due->pts_ms;
        if (slot->state == SLOT_SHOWN || is_stale) {
            slot->state = SLOT_FREE;
        }
    }
    due->state = SLOT_SHOWN;
    p->needs_first_frame = false;
    pthread_cond_signal(&p->cond);  // Slots were freed.
    return true;
}

static bool player_has_ready_locked(const MediaPlayer *p) {
    for (int i = 0; i < PLAYER_SLOTS; i++) {
        if (p->slots[i].state == SLOT_READY) {
            return true;
        }
    }
    return false;
}

static void player_fill_frame_locked(const MediaPlayer *p, MediaVideoFrame *out) {
    for (int i = 0; i < PLAYER_SLOTS; i++) {
        const PictureSlot *slot = &p->slots[i];
        if (slot->state != SLOT_SHOWN) {
            continue;
        }
        size_t luma = (size_t)p->width * p->height;
        size_t chroma = (size_t)(p->width / 2u) * (p->height / 2u);
        out->planes[0] = slot->pixels;
        out->planes[1] = slot->pixels + luma;
        out->planes[2] = slot->pixels + luma + chroma;
        out->pitches[0] = (int)p->width;
        out->pitches[1] = (int)(p->width / 2u);
        out->pitches[2] = (int)(p->width / 2u);
        out->width = p->width;
        out->height = p->height;
        return;
    }
}

MediaPlayerStatus media_player_update(MediaPlayer *player) {
    MediaPlayerStatus status = {0};
    if (player == NULL) {
        status.state = MEDIA_PLAYER_FAILED;
        return status;
    }
    MediaPlayer *p = player;
    pthread_mutex_lock(&p->lock);
    if (p->state == MEDIA_PLAYER_PLAYING) {
        player_maybe_leave_audio_clock(p);
        uint32_t clock = player_clock_locked(p);
        status.has_new_frame = p->has_video && player_pick_frame_locked(p, clock);
        bool is_done = p->audio_eof && p->video_eof && !p->use_audio_clock && !player_has_ready_locked(p) &&
                       p->seek_gen == p->applied_seek_gen;
        if (is_done && (p->duration_ms == 0 || clock >= p->duration_ms || !p->has_video)) {
            p->state = MEDIA_PLAYER_ENDED;
        }
        status.position_ms = clock;
    }
    if (p->state == MEDIA_PLAYER_ENDED) {
        status.position_ms = p->duration_ms;
    }
    if (p->duration_ms > 0 && status.position_ms > p->duration_ms) {
        status.position_ms = p->duration_ms;
    }
    status.state = p->state;
    status.error = p->error;
    status.has_video = p->has_video;
    status.is_paused = p->is_paused;
    status.width = p->width;
    status.height = p->height;
    status.duration_ms = p->duration_ms;
    if (status.has_new_frame) {
        player_fill_frame_locked(p, &status.frame);
    }
    pthread_mutex_unlock(&p->lock);
    return status;
}
