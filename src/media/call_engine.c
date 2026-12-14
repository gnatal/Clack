#include "media/call_engine.h"

#include <SDL3/SDL.h>
#include <errno.h>
#include <libavutil/pixfmt.h>
#include <opus.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "crypto/media_crypto.h"
#include "media/call_dsp.h"
#include "media/screen_capture.h"
#include "media/video_blur.h"
#include "net/call_wire.h"
#include "net/jitter.h"
#include "net/link.h"
#include "platform/plat_net.h"

#define CALL_OPUS_BITRATE          32000
#define CALL_OPUS_MAX_PACKET       400u
#define CALL_POLL_MS               5
#define CALL_PING_INTERVAL_MS      1000ll
#define CALL_RELAY_KEEPALIVE_MS    2000ll
#define CALL_P2P_FALLBACK_MS       1500ll
#define CALL_VIDEO_INTERVAL_MS     (1000ll / CALL_VIDEO_FPS)
#define CALL_REMOTE_VIDEO_STALE_MS 3000ll
#define CALL_REMOTE_SPEAK_HANGOVER 10u
#define CALL_UDP_RX_BATCH          64u

typedef struct {
    uint8_t *i420;
    uint32_t width;
    uint32_t height;
    uint32_t generation;
    int64_t updated_ms;
} VideoBuf;

struct CallEngine {
    CallWakeFn wake_fn;
    void *wake_userdata;

    pthread_mutex_t lock;
    pthread_t thread;
    bool has_thread;
    atomic_bool should_stop;

    // Preferred devices (0 = system default). Guarded by lock.
    uint32_t pref_mic_id;
    uint32_t pref_speaker_id;
    uint32_t pref_cam_id;

    // Active state (guarded by lock).
    CallState state;
    uint64_t call_id;
    bool is_muted;
    bool cam_enabled;
    bool cam_desired;
    bool screen_enabled;
    bool blur_enabled;
    bool relay_only;
    bool using_relay;
    bool has_direct_peer;
    bool has_relay_addr;
    struct sockaddr_in direct_addr;
    struct sockaddr_in relay_addr;
    uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
    int udp_fd;
    uint16_t local_udp_port;

    // Crypto & codecs (owned by engine; destroyed on stop).
    MediaCrypto *crypto;
    OpusEncoder *opus_enc;
    OpusDecoder *opus_dec;
    CallVideoEnc *vid_enc;
    CallVideoDec *vid_dec;
    CallVideoReasm vid_reasm;
    JitterBuffer jitter;
    CallDsp dsp;

    // Hardware handles (guarded by lock; strictly NULL when CALL_STATE_IDLE).
    SDL_AudioStream *mic_stream;
    SDL_AudioStream *speaker_stream;
    SDL_Camera *camera;
    ScreenCapture *screen_cap;
    uint32_t active_mic_id;
    uint32_t active_speaker_id;
    uint32_t active_cam_id;
    bool want_reopen_mic;
    bool want_reopen_speaker;
    bool want_reopen_cam;
    bool want_keyframe;

    // Shared video buffers (guarded by lock).
    VideoBuf local_video;
    VideoBuf remote_video;

    // Telemetry (guarded by lock).
    bool is_local_speaking;
    bool is_remote_speaking;
    uint32_t remote_speak_hangover;
    float local_level;
    float remote_level;
    uint32_t rtt_ms;
    uint32_t loss_permille;
    uint32_t jitter_ms;
    char safety_code[CRYPTO_SAFETY_CODE_CHARS];
    bool has_notice;
    char notice[CALL_NOTICE_BYTES];

    // Worker-only counters.
    uint32_t audio_seq;
    uint32_t video_frame_id;
    int64_t start_ms;
    int64_t last_direct_rx_ms;
    int64_t last_ping_ms;
    int64_t last_keepalive_ms;
    int64_t last_audio_tick_ms;
    int64_t last_video_tick_ms;
    int64_t last_screen_tick_ms;
    uint8_t *vid_scratch_i420;
    uint8_t *vid_scratch_pkt;
    uint8_t *blur_scratch;
};

// ===========================================================================
// Small helpers
// ===========================================================================

static void be_put_u16(uint8_t *out, uint16_t v) {
    out[0] = (uint8_t)(v >> 8);
    out[1] = (uint8_t)v;
}

static void be_put_u32(uint8_t *out, uint32_t v) {
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
}

static void be_put_u64(uint8_t *out, uint64_t v) {
    for (size_t i = 0; i < 8; i++) {
        out[i] = (uint8_t)(v >> (56u - 8u * i));
    }
}

static uint16_t be_get_u16(const uint8_t *in) {
    return (uint16_t)(((unsigned)in[0] << 8) | in[1]);
}

static uint32_t be_get_u32(const uint8_t *in) {
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) | ((uint32_t)in[2] << 8) |
           (uint32_t)in[3];
}

static uint64_t be_get_u64(const uint8_t *in) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8; i++) {
        v = (v << 8) | in[i];
    }
    return v;
}

static void call_notify_ui(const CallEngine *e) {
    if (e->wake_fn != NULL) {
        e->wake_fn(e->wake_userdata);
    }
}

static void call_set_notice_locked(CallEngine *e, const char *text) {
    snprintf(e->notice, sizeof(e->notice), "%s", text);
    e->has_notice = true;
}

static CallQuality call_compute_quality(uint32_t rtt_ms, uint32_t loss_permille, bool has_rtt) {
    if (!has_rtt) {
        return CALL_QUALITY_UNKNOWN;
    }
    if (rtt_ms < 120u && loss_permille < 20u) {
        return CALL_QUALITY_GOOD;
    }
    if (rtt_ms < 260u && loss_permille < 60u) {
        return CALL_QUALITY_FAIR;
    }
    return CALL_QUALITY_POOR;
}

// ===========================================================================
// UDP socket & sending
// ===========================================================================

static ErrCode call_open_udp_locked(CallEngine *e) {
    if (e->udp_fd >= 0) {
        return ERR_OK;
    }
    int fd = plat_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return ERR_NET;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = 0;
    socklen_t len = (socklen_t)sizeof(addr);
    if (plat_bind(fd, (struct sockaddr *)&addr, len) < 0 || link_set_nonblocking(fd) != ERR_OK ||
        plat_getsockname(fd, (struct sockaddr *)&addr, &len) < 0) {
        plat_socket_close(fd);
        return ERR_NET;
    }
    e->udp_fd = fd;
    e->local_udp_port = ntohs(addr.sin_port);
    return ERR_OK;
}

static bool call_resolve_ipv4(const char *host, uint16_t port, struct sockaddr_in *out) {
    if (host == NULL || host[0] == '\0' || port == 0) {
        return false;
    }
    char port_s[8];
    snprintf(port_s, sizeof(port_s), "%u", (unsigned)port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_s, &hints, &res) != 0 || res == NULL) {
        return false;
    }
    memcpy(out, res->ai_addr, sizeof(*out));
    freeaddrinfo(res);
    return true;
}

static void call_send_relay_keepalive(CallEngine *e) {
    if (e->udp_fd < 0 || !e->has_relay_addr) {
        return;
    }
    uint8_t pkt[CALL_UDP_RELAY_HDR_BYTES];
    pkt[0] = CALL_UDP_RELAY_MAGIC;
    memcpy(&pkt[1], e->relay_token, PROTO_RELAY_TOKEN_BYTES);
    ssize_t ignored = plat_sendto(e->udp_fd, pkt, sizeof(pkt), (const struct sockaddr *)&e->relay_addr,
                                  (socklen_t)sizeof(e->relay_addr));
    (void)ignored;
}

static void call_send_encrypted(CallEngine *e, uint8_t flags, const uint8_t *plain, size_t len) {
    if (e->udp_fd < 0 || e->crypto == NULL) {
        return;
    }
    uint8_t wire[CALL_UDP_MAX_DATAGRAM];
    size_t offset = e->using_relay ? CALL_UDP_RELAY_HDR_BYTES : 0u;
    size_t sealed_len = 0;
    ErrCode err = media_crypto_seal(e->crypto, flags, bytes_make(plain, len),
                                    &wire[offset], sizeof(wire) - offset, &sealed_len);
    if (err != ERR_OK) {
        return;
    }
    if (e->using_relay) {
        if (!e->has_relay_addr) {
            return;
        }
        wire[0] = CALL_UDP_RELAY_MAGIC;
        memcpy(&wire[1], e->relay_token, PROTO_RELAY_TOKEN_BYTES);
        ssize_t ignored = plat_sendto(e->udp_fd, wire, offset + sealed_len,
                                      (const struct sockaddr *)&e->relay_addr, (socklen_t)sizeof(e->relay_addr));
        (void)ignored;
        return;
    }
    if (e->has_direct_peer) {
        ssize_t ignored = plat_sendto(e->udp_fd, wire, sealed_len, (const struct sockaddr *)&e->direct_addr,
                                      (socklen_t)sizeof(e->direct_addr));
        (void)ignored;
    }
}

// ===========================================================================
// Hardware device lifecycle (lock held)
// ===========================================================================

static void call_close_mic_locked(CallEngine *e) {
    if (e->mic_stream != NULL) {
        SDL_DestroyAudioStream(e->mic_stream);
        e->mic_stream = NULL;
    }
    e->active_mic_id = 0;
}

static void call_close_speaker_locked(CallEngine *e) {
    if (e->speaker_stream != NULL) {
        SDL_DestroyAudioStream(e->speaker_stream);
        e->speaker_stream = NULL;
    }
    e->active_speaker_id = 0;
}

static void call_close_camera_locked(CallEngine *e) {
    if (e->camera != NULL) {
        SDL_CloseCamera(e->camera);
        e->camera = NULL;
    }
    e->active_cam_id = 0;
    e->cam_enabled = false;
}

static void call_open_mic_locked(CallEngine *e) {
    call_close_mic_locked(e);
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
    SDL_AudioSpec spec = {
        .format = SDL_AUDIO_S16,
        .channels = (int)CALL_AUDIO_CHANNELS,
        .freq = (int)CALL_AUDIO_RATE,
    };
    SDL_AudioDeviceID dev = (e->pref_mic_id != 0) ? (SDL_AudioDeviceID)e->pref_mic_id
                                                  : SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    e->mic_stream = SDL_OpenAudioDeviceStream(dev, &spec, NULL, NULL);
    if (e->mic_stream == NULL && dev != SDL_AUDIO_DEVICE_DEFAULT_RECORDING) {
        e->mic_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, NULL, NULL);
    }
    if (e->mic_stream == NULL) {
        LOG_WARN("call mic unavailable: %s", SDL_GetError());
        call_set_notice_locked(e, "No microphone available (receive-only call).");
        return;
    }
    e->active_mic_id = (uint32_t)SDL_GetAudioStreamDevice(e->mic_stream);
    SDL_ResumeAudioStreamDevice(e->mic_stream);
}

static void call_open_speaker_locked(CallEngine *e) {
    call_close_speaker_locked(e);
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
    SDL_AudioSpec spec = {
        .format = SDL_AUDIO_S16,
        .channels = (int)CALL_AUDIO_CHANNELS,
        .freq = (int)CALL_AUDIO_RATE,
    };
    SDL_AudioDeviceID dev = (e->pref_speaker_id != 0) ? (SDL_AudioDeviceID)e->pref_speaker_id
                                                      : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    e->speaker_stream = SDL_OpenAudioDeviceStream(dev, &spec, NULL, NULL);
    if (e->speaker_stream == NULL && dev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        e->speaker_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    }
    if (e->speaker_stream == NULL) {
        LOG_WARN("call speaker unavailable: %s", SDL_GetError());
        call_set_notice_locked(e, "No audio output device available.");
        return;
    }
    e->active_speaker_id = (uint32_t)SDL_GetAudioStreamDevice(e->speaker_stream);
    SDL_ResumeAudioStreamDevice(e->speaker_stream);
}

static void call_open_camera_locked(CallEngine *e) {
    call_close_camera_locked(e);
    if (!e->cam_desired) {
        return;
    }
    if ((SDL_WasInit(SDL_INIT_CAMERA) & SDL_INIT_CAMERA) == 0) {
        SDL_InitSubSystem(SDL_INIT_CAMERA);
    }
    SDL_CameraID target = (SDL_CameraID)e->pref_cam_id;
    int count = 0;
    SDL_CameraID *cams = SDL_GetCameras(&count);
    if (cams == NULL || count <= 0) {
        SDL_free(cams);
        e->cam_desired = false;
        call_set_notice_locked(e, "No webcam detected.");
        return;
    }
    bool found = false;
    for (int i = 0; i < count; i++) {
        if (cams[i] == target) {
            found = true;
            break;
        }
    }
    if (!found) {
        target = cams[0];
    }
    SDL_free(cams);

    SDL_CameraSpec spec = {
        .format = SDL_PIXELFORMAT_ABGR8888,
        .width = (int)CALL_VIDEO_ENC_W,
        .height = (int)CALL_VIDEO_ENC_H,
        .framerate_numerator = (int)CALL_VIDEO_FPS,
        .framerate_denominator = 1,
    };
    e->camera = SDL_OpenCamera(target, &spec);
    if (e->camera == NULL) {
        e->camera = SDL_OpenCamera(target, NULL);  // Accept native camera format.
    }
    if (e->camera == NULL) {
        LOG_WARN("could not open camera: %s", SDL_GetError());
        e->cam_desired = false;
        call_set_notice_locked(e, "Could not open camera.");
        return;
    }
    e->active_cam_id = (uint32_t)SDL_GetCameraID(e->camera);
    e->cam_enabled = true;
    e->want_keyframe = true;
}

// ===========================================================================
// Worker thread: audio, video, UDP receive, pings
// ===========================================================================

static void call_handle_audio_capture(CallEngine *e, int64_t now_ms) {
    int16_t pcm[CALL_AUDIO_FRAME_SAMPLES];
    bool have_frame = false;
    bool is_muted = false;
    pthread_mutex_lock(&e->lock);
    is_muted = e->is_muted;
    if (e->mic_stream != NULL) {
        int needed = (int)(CALL_AUDIO_FRAME_SAMPLES * sizeof(int16_t));
        if (SDL_GetAudioStreamAvailable(e->mic_stream) >= needed) {
            int got = SDL_GetAudioStreamData(e->mic_stream, pcm, needed);
            have_frame = (got == needed);
        }
        // Drain excess buildup so latency never creeps up.
        int max_queued = needed * 4;
        while (SDL_GetAudioStreamAvailable(e->mic_stream) > max_queued) {
            int16_t drop[CALL_AUDIO_FRAME_SAMPLES];
            if (SDL_GetAudioStreamData(e->mic_stream, drop, needed) <= 0) {
                break;
            }
        }
    }
    pthread_mutex_unlock(&e->lock);

    if (!have_frame) {
        return;
    }
    if (is_muted) {
        pthread_mutex_lock(&e->lock);
        e->is_local_speaking = false;
        e->local_level = 0.0f;
        pthread_mutex_unlock(&e->lock);
        return;
    }
    call_dsp_process_mic(&e->dsp, pcm);
    pthread_mutex_lock(&e->lock);
    e->is_local_speaking = e->dsp.is_speaking;
    e->local_level = e->dsp.speech_level;
    pthread_mutex_unlock(&e->lock);

    if (e->opus_enc == NULL) {
        return;
    }
    uint8_t plain[CALL_MEDIA_AUDIO_HDR_BYTES + CALL_OPUS_MAX_PACKET];
    opus_int32 encoded = opus_encode(e->opus_enc, pcm, (int)CALL_AUDIO_FRAME_SAMPLES,
                                     &plain[CALL_MEDIA_AUDIO_HDR_BYTES], CALL_OPUS_MAX_PACKET);
    if (encoded <= 0) {
        return;
    }
    plain[0] = (uint8_t)CALL_MEDIA_AUDIO;
    be_put_u32(&plain[1], (uint32_t)(now_ms - e->start_ms));
    be_put_u32(&plain[5], ++e->audio_seq);
    call_send_encrypted(e, 0u, plain, CALL_MEDIA_AUDIO_HDR_BYTES + (size_t)encoded);
}

static void call_handle_audio_playout(CallEngine *e) {
    if (e->opus_dec == NULL) {
        return;
    }
    uint8_t opus_pkt[JITTER_MAX_PACKET_BYTES];
    size_t opus_len = 0;
    JitterPopResult res = jitter_pop(&e->jitter, opus_pkt, sizeof(opus_pkt), &opus_len);
    int16_t pcm[CALL_AUDIO_FRAME_SAMPLES];
    int decoded = 0;
    if (res == JITTER_POP_FRAME) {
        decoded = opus_decode(e->opus_dec, opus_pkt, (opus_int32)opus_len, pcm,
                              (int)CALL_AUDIO_FRAME_SAMPLES, 0);
    } else if (res == JITTER_POP_PLC) {
        // Opus native Packet Loss Concealment keeps speech intelligible.
        decoded = opus_decode(e->opus_dec, NULL, 0, pcm, (int)CALL_AUDIO_FRAME_SAMPLES, 0);
    } else {
        memset(pcm, 0, sizeof(pcm));
        decoded = (int)CALL_AUDIO_FRAME_SAMPLES;
    }
    if (decoded != (int)CALL_AUDIO_FRAME_SAMPLES) {
        return;
    }
    call_dsp_feed_speaker(&e->dsp, pcm);
    float lvl = (res == JITTER_POP_EMPTY) ? 0.0f : call_dsp_frame_level(pcm);

    pthread_mutex_lock(&e->lock);
    if (e->speaker_stream != NULL) {
        int queued = SDL_GetAudioStreamQueued(e->speaker_stream);
        int max_out = (int)(CALL_AUDIO_FRAME_SAMPLES * sizeof(int16_t) * 6u);
        if (queued < max_out) {
            SDL_PutAudioStreamData(e->speaker_stream, pcm,
                                   (int)(CALL_AUDIO_FRAME_SAMPLES * sizeof(int16_t)));
        }
    }
    e->remote_level = e->remote_level * 0.65f + lvl * 0.35f;
    if (lvl > 0.08f) {
        e->remote_speak_hangover = CALL_REMOTE_SPEAK_HANGOVER;
        e->is_remote_speaking = true;
    } else if (e->remote_speak_hangover > 0) {
        e->remote_speak_hangover--;
        e->is_remote_speaking = true;
    } else {
        e->is_remote_speaking = false;
    }
    JitterStats js = jitter_stats(&e->jitter);
    e->loss_permille = js.loss_permille;
    e->jitter_ms = js.jitter_ms;
    pthread_mutex_unlock(&e->lock);
}

static void call_publish_video(CallEngine *e, VideoBuf *buf, const uint8_t *i420,
                               uint32_t w, uint32_t h, int64_t now_ms) {
    size_t bytes = (size_t)w * (size_t)h * 3u / 2u;
    if (bytes > CALL_I420_MAX_BYTES || buf->i420 == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    memcpy(buf->i420, i420, bytes);
    buf->width = w;
    buf->height = h;
    buf->generation++;
    buf->updated_ms = now_ms;
    pthread_mutex_unlock(&e->lock);
    call_notify_ui(e);
}

static void call_send_video_packet(CallEngine *e, const uint8_t *vp8, size_t len,
                                   uint32_t w, uint32_t h, bool is_kf, int64_t now_ms) {
    uint16_t frag_count = (uint16_t)((len + CALL_VIDEO_FRAG_MAX_BYTES - 1u) /
                                     CALL_VIDEO_FRAG_MAX_BYTES);
    if (frag_count == 0 || frag_count > CALL_VIDEO_MAX_FRAGS) {
        return;
    }
    uint32_t frame_id = ++e->video_frame_id;
    uint32_t ts = (uint32_t)(now_ms - e->start_ms);
    uint8_t plain[CALL_MEDIA_VIDEO_HDR_BYTES + CALL_VIDEO_FRAG_MAX_BYTES];
    for (uint16_t i = 0; i < frag_count; i++) {
        size_t off = (size_t)i * CALL_VIDEO_FRAG_MAX_BYTES;
        size_t chunk = len - off;
        if (chunk > CALL_VIDEO_FRAG_MAX_BYTES) {
            chunk = CALL_VIDEO_FRAG_MAX_BYTES;
        }
        plain[0] = (uint8_t)CALL_MEDIA_VIDEO_FRAG;
        be_put_u32(&plain[1], ts);
        be_put_u32(&plain[5], frame_id);
        be_put_u16(&plain[9], i);
        be_put_u16(&plain[11], frag_count);
        be_put_u16(&plain[13], (uint16_t)w);
        be_put_u16(&plain[15], (uint16_t)h);
        plain[17] = is_kf ? 1u : 0u;
        memcpy(&plain[CALL_MEDIA_VIDEO_HDR_BYTES], &vp8[off], chunk);
        call_send_encrypted(e, MEDIA_FLAG_VIDEO, plain, CALL_MEDIA_VIDEO_HDR_BYTES + chunk);
    }
}

// SDL 3.4 turned the permission result into an enum; 3.2 (Debian trixie)
// returns 1 for approved.
static bool call_camera_is_approved(SDL_Camera *camera) {
#if SDL_VERSION_ATLEAST(3, 4, 0)
    return SDL_GetCameraPermissionState(camera) == SDL_CAMERA_PERMISSION_STATE_APPROVED;
#else
    return SDL_GetCameraPermissionState(camera) == 1;
#endif
}

static void call_handle_video_capture(CallEngine *e, int64_t now_ms) {
    SDL_Surface *frame = NULL;
    bool force_kf = false;
    bool do_screen = false;
    bool do_blur = false;
    pthread_mutex_lock(&e->lock);
    do_screen = e->screen_enabled && e->screen_cap != NULL;
    do_blur = e->blur_enabled;
    if (!do_screen && e->camera != NULL &&
        call_camera_is_approved(e->camera)) {
        Uint64 ts = 0;
        frame = SDL_AcquireCameraFrame(e->camera, &ts);
    }
    force_kf = e->want_keyframe;
    if (frame != NULL) {
        e->want_keyframe = false;
    }
    pthread_mutex_unlock(&e->lock);

    ErrCode err = ERR_IO;
    if (do_screen) {
        if (now_ms - e->last_screen_tick_ms < 100) {
            return;  // ~10 fps screen share.
        }
        e->last_screen_tick_ms = now_ms;
        uint32_t sw = 0, sh = 0;
        pthread_mutex_lock(&e->lock);
        if (e->screen_cap != NULL && e->vid_scratch_i420 != NULL) {
            err = screen_capture_grab_i420(e->screen_cap, e->vid_scratch_i420,
                                           CALL_I420_MAX_BYTES, &sw, &sh);
            if (err == ERR_OK) {
                e->want_keyframe = false;
            }
        }
        pthread_mutex_unlock(&e->lock);
        if (err != ERR_OK) {
            return;
        }
    } else {
        if (frame == NULL) {
            return;
        }
        SDL_Surface *rgba = (frame->format == SDL_PIXELFORMAT_ABGR8888)
                                ? frame
                                : SDL_ConvertSurface(frame, SDL_PIXELFORMAT_ABGR8888);
        if (rgba != NULL && e->vid_scratch_i420 != NULL) {
            const uint8_t *planes[4] = {(const uint8_t *)rgba->pixels, NULL, NULL, NULL};
            int strides[4] = {rgba->pitch, 0, 0, 0};
            err = call_video_scale_to_i420((int)AV_PIX_FMT_RGBA, planes, strides, rgba->w, rgba->h,
                                           CALL_VIDEO_ENC_W, CALL_VIDEO_ENC_H, e->vid_scratch_i420);
        }
        if (rgba != NULL && rgba != frame) {
            SDL_DestroySurface(rgba);
        }
        pthread_mutex_lock(&e->lock);
        if (e->camera != NULL) {
            SDL_ReleaseCameraFrame(e->camera, frame);
        }
        pthread_mutex_unlock(&e->lock);
        if (err != ERR_OK) {
            return;
        }
        if (do_blur && e->blur_scratch != NULL) {
            size_t blur_cap = (size_t)CALL_VIDEO_ENC_W * (size_t)CALL_VIDEO_ENC_H * 2u;
            (void)video_blur_i420(e->vid_scratch_i420, CALL_VIDEO_ENC_W, CALL_VIDEO_ENC_H,
                                  VIDEO_BLUR_DEFAULT_RADIUS, e->blur_scratch, blur_cap);
        }
    }
    call_publish_video(e, &e->local_video, e->vid_scratch_i420, CALL_VIDEO_ENC_W,
                       CALL_VIDEO_ENC_H, now_ms);
    if (e->vid_enc == NULL || e->vid_scratch_pkt == NULL) {
        return;
    }
    size_t y_bytes = (size_t)CALL_VIDEO_ENC_W * CALL_VIDEO_ENC_H;
    size_t uv_bytes = (size_t)(CALL_VIDEO_ENC_W / 2u) * (CALL_VIDEO_ENC_H / 2u);
    size_t encoded_len = 0;
    bool is_kf = false;
    err = call_video_enc_encode_i420(e->vid_enc, e->vid_scratch_i420,
                                     e->vid_scratch_i420 + y_bytes,
                                     e->vid_scratch_i420 + y_bytes + uv_bytes,
                                     (int)CALL_VIDEO_ENC_W, (int)(CALL_VIDEO_ENC_W / 2u),
                                     force_kf, e->vid_scratch_pkt, CALL_VIDEO_MAX_FRAME_BYTES,
                                     &encoded_len, &is_kf);
    if (err == ERR_OK && encoded_len > 0) {
        call_send_video_packet(e, e->vid_scratch_pkt, encoded_len, CALL_VIDEO_ENC_W,
                               CALL_VIDEO_ENC_H, is_kf, now_ms);
    }
}

static void call_send_keyframe_req(CallEngine *e, int64_t now_ms) {
    uint8_t plain[CALL_MEDIA_HDR_BYTES];
    plain[0] = (uint8_t)CALL_MEDIA_KEYFRAME_REQ;
    be_put_u32(&plain[1], (uint32_t)(now_ms - e->start_ms));
    call_send_encrypted(e, MEDIA_FLAG_CONTROL, plain, sizeof(plain));
}

static void call_send_ping(CallEngine *e, int64_t now_ms) {
    JitterStats js = jitter_stats(&e->jitter);
    uint8_t plain[CALL_MEDIA_PING_BYTES];
    plain[0] = (uint8_t)CALL_MEDIA_PING;
    be_put_u32(&plain[1], (uint32_t)(now_ms - e->start_ms));
    be_put_u64(&plain[5], (uint64_t)now_ms);
    be_put_u16(&plain[13], (uint16_t)js.loss_permille);
    be_put_u16(&plain[15], (uint16_t)js.jitter_ms);
    call_send_encrypted(e, MEDIA_FLAG_CONTROL, plain, sizeof(plain));
}

static void call_dispatch_plain(CallEngine *e, const uint8_t *plain, size_t len, int64_t now_ms) {
    if (len < CALL_MEDIA_HDR_BYTES) {
        return;
    }
    uint8_t kind = plain[0];
    uint32_t ts_ms = be_get_u32(&plain[1]);
    if (kind == (uint8_t)CALL_MEDIA_AUDIO && len > CALL_MEDIA_AUDIO_HDR_BYTES) {
        uint32_t seq = be_get_u32(&plain[5]);
        jitter_push(&e->jitter, seq, ts_ms, &plain[CALL_MEDIA_AUDIO_HDR_BYTES],
                    len - CALL_MEDIA_AUDIO_HDR_BYTES, now_ms);
        return;
    }
    if (kind == (uint8_t)CALL_MEDIA_VIDEO_FRAG && len > CALL_MEDIA_VIDEO_HDR_BYTES) {
        uint32_t frame_id = be_get_u32(&plain[5]);
        uint16_t frag_idx = be_get_u16(&plain[9]);
        uint16_t frag_cnt = be_get_u16(&plain[11]);
        uint16_t vw = be_get_u16(&plain[13]);
        uint16_t vh = be_get_u16(&plain[15]);
        bool is_kf = plain[17] != 0;
        size_t full_len = 0;
        bool dropped = false;
        if (e->vid_scratch_pkt == NULL || e->vid_scratch_i420 == NULL || e->vid_dec == NULL) {
            return;
        }
        bool ready = call_video_reasm_push(&e->vid_reasm, frame_id, frag_idx, frag_cnt, vw, vh,
                                           is_kf, &plain[CALL_MEDIA_VIDEO_HDR_BYTES],
                                           len - CALL_MEDIA_VIDEO_HDR_BYTES, e->vid_scratch_pkt,
                                           CALL_VIDEO_MAX_FRAME_BYTES, &full_len, &dropped);
        if (dropped) {
            call_send_keyframe_req(e, now_ms);
        }
        if (ready && full_len > 0) {
            uint32_t out_w = 0;
            uint32_t out_h = 0;
            if (call_video_dec_decode(e->vid_dec, e->vid_scratch_pkt, full_len,
                                      e->vid_scratch_i420, CALL_I420_MAX_BYTES,
                                      &out_w, &out_h) == ERR_OK && out_w > 0 && out_h > 0) {
                call_publish_video(e, &e->remote_video, e->vid_scratch_i420, out_w, out_h, now_ms);
            } else {
                call_send_keyframe_req(e, now_ms);
            }
        }
        return;
    }
    if (kind == (uint8_t)CALL_MEDIA_PING && len == CALL_MEDIA_PING_BYTES) {
        JitterStats js = jitter_stats(&e->jitter);
        uint8_t pong[CALL_MEDIA_PING_BYTES];
        pong[0] = (uint8_t)CALL_MEDIA_PONG;
        be_put_u32(&pong[1], (uint32_t)(now_ms - e->start_ms));
        memcpy(&pong[5], &plain[5], 8);
        be_put_u16(&pong[13], (uint16_t)js.loss_permille);
        be_put_u16(&pong[15], (uint16_t)js.jitter_ms);
        call_send_encrypted(e, MEDIA_FLAG_CONTROL, pong, sizeof(pong));
        return;
    }
    if (kind == (uint8_t)CALL_MEDIA_PONG && len == CALL_MEDIA_PING_BYTES) {
        uint64_t sent_ms = be_get_u64(&plain[5]);
        if (now_ms >= (int64_t)sent_ms) {
            uint32_t sample = (uint32_t)(now_ms - (int64_t)sent_ms);
            pthread_mutex_lock(&e->lock);
            e->rtt_ms = (e->rtt_ms == 0) ? sample : (e->rtt_ms * 3u + sample) / 4u;
            pthread_mutex_unlock(&e->lock);
            call_notify_ui(e);
        }
        return;
    }
    if (kind == (uint8_t)CALL_MEDIA_KEYFRAME_REQ) {
        pthread_mutex_lock(&e->lock);
        e->want_keyframe = true;
        pthread_mutex_unlock(&e->lock);
    }
}

static void call_drain_udp(CallEngine *e, int64_t now_ms) {
    if (e->udp_fd < 0 || e->crypto == NULL) {
        return;
    }
    uint8_t wire[CALL_UDP_MAX_DATAGRAM];
    uint8_t plain[MEDIA_CRYPTO_MAX_PAYLOAD];
    for (uint32_t i = 0; i < CALL_UDP_RX_BATCH; i++) {
        struct sockaddr_in from = {0};
        socklen_t from_len = (socklen_t)sizeof(from);
        ssize_t n = plat_recvfrom(e->udp_fd, wire, sizeof(wire), (struct sockaddr *)&from, &from_len);
        if (n <= 0) {
            return;
        }
        size_t len = (size_t)n;
        const uint8_t *media = wire;
        size_t media_len = len;
        bool was_relayed = false;
        if (len > CALL_UDP_RELAY_HDR_BYTES && wire[0] == CALL_UDP_RELAY_MAGIC) {
            if (!crypto_bytes_equal(&wire[1], e->relay_token, PROTO_RELAY_TOKEN_BYTES)) {
                continue;
            }
            media = &wire[CALL_UDP_RELAY_HDR_BYTES];
            media_len = len - CALL_UDP_RELAY_HDR_BYTES;
            was_relayed = true;
        }
        size_t plain_len = 0;
        if (media_crypto_open(e->crypto, bytes_make(media, media_len), NULL, NULL,
                              plain, sizeof(plain), &plain_len) != ERR_OK) {
            continue;
        }
        if (!was_relayed && !e->relay_only) {
            // Direct P2P packet authenticated! Keep using direct path (even if NAT remapped).
            e->last_direct_rx_ms = now_ms;
            e->direct_addr = from;
            e->has_direct_peer = true;
            pthread_mutex_lock(&e->lock);
            e->using_relay = false;
            pthread_mutex_unlock(&e->lock);
        }
        call_dispatch_plain(e, plain, plain_len, now_ms);
    }
}

static void call_apply_device_requests(CallEngine *e) {
    pthread_mutex_lock(&e->lock);
    if (e->want_reopen_mic) {
        e->want_reopen_mic = false;
        call_open_mic_locked(e);
    }
    if (e->want_reopen_speaker) {
        e->want_reopen_speaker = false;
        call_open_speaker_locked(e);
    }
    if (e->want_reopen_cam) {
        e->want_reopen_cam = false;
        if (e->cam_desired) {
            call_open_camera_locked(e);
        } else {
            call_close_camera_locked(e);
        }
    }
    pthread_mutex_unlock(&e->lock);
}

static void *call_thread_main(void *arg) {
    CallEngine *e = arg;
    e->start_ms = link_now_ms();
    e->last_audio_tick_ms = e->start_ms;
    e->last_video_tick_ms = e->start_ms;
    e->last_ping_ms = e->start_ms - CALL_PING_INTERVAL_MS;
    e->last_keepalive_ms = e->start_ms - CALL_RELAY_KEEPALIVE_MS;

    while (!atomic_load(&e->should_stop)) {
        call_apply_device_requests(e);
        if (e->udp_fd >= 0) {
            PlatPollFd pfd = plat_pollfd(e->udp_fd, POLLIN);
            (void)plat_poll(&pfd, 1, CALL_POLL_MS);
        } else {
            SDL_Delay(CALL_POLL_MS);
        }
        int64_t now = link_now_ms();
        call_drain_udp(e, now);

        // Fallback to hub UDP relay if direct P2P hole-punching hasn't answered.
        if (!e->relay_only && !e->using_relay && e->has_relay_addr &&
            e->last_direct_rx_ms == 0 && (now - e->start_ms) >= CALL_P2P_FALLBACK_MS) {
            pthread_mutex_lock(&e->lock);
            e->using_relay = true;
            pthread_mutex_unlock(&e->lock);
            call_notify_ui(e);
        }

        if (now - e->last_keepalive_ms >= CALL_RELAY_KEEPALIVE_MS) {
            e->last_keepalive_ms = now;
            call_send_relay_keepalive(e);
        }
        if (now - e->last_ping_ms >= CALL_PING_INTERVAL_MS) {
            e->last_ping_ms = now;
            call_send_ping(e, now);
        }
        // Catch up audio ticks in 20 ms steps (cap at 3 ticks to prevent burst spirals).
        for (int ticks = 0; ticks < 3 && (now - e->last_audio_tick_ms) >= (int64_t)CALL_AUDIO_FRAME_MS;
             ticks++) {
            e->last_audio_tick_ms += (int64_t)CALL_AUDIO_FRAME_MS;
            call_handle_audio_capture(e, now);
            call_handle_audio_playout(e);
        }
        if (now - e->last_video_tick_ms >= CALL_VIDEO_INTERVAL_MS) {
            e->last_video_tick_ms = now;
            call_handle_video_capture(e, now);
        }
    }
    return NULL;
}

// ===========================================================================
// Public API (UI thread)
// ===========================================================================

ErrCode call_engine_create(CallWakeFn wake_fn, void *wake_userdata, CallEngine **out_engine) {
    if (out_engine == NULL) {
        return ERR_INVALID_ARG;
    }
    CallEngine *e = calloc(1, sizeof(*e));
    if (e == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (pthread_mutex_init(&e->lock, NULL) != 0) {
        free(e);
        return ERR_THREAD;
    }
    e->wake_fn = wake_fn;
    e->wake_userdata = wake_userdata;
    e->udp_fd = -1;
    atomic_init(&e->should_stop, false);
    e->local_video.i420 = bigbuf_alloc(CALL_I420_MAX_BYTES);
    e->remote_video.i420 = bigbuf_alloc(CALL_I420_MAX_BYTES);
    e->vid_scratch_i420 = bigbuf_alloc(CALL_I420_MAX_BYTES);
    e->vid_scratch_pkt = bigbuf_alloc(CALL_VIDEO_MAX_FRAME_BYTES);
    e->blur_scratch = bigbuf_alloc((size_t)CALL_VIDEO_ENC_W * (size_t)CALL_VIDEO_ENC_H * 2u);
    if (e->local_video.i420 == NULL || e->remote_video.i420 == NULL ||
        e->vid_scratch_i420 == NULL || e->vid_scratch_pkt == NULL || e->blur_scratch == NULL) {
        call_engine_destroy(&e);
        return ERR_OUT_OF_MEMORY;
    }
    *out_engine = e;
    return ERR_OK;
}

void call_engine_stop(CallEngine *e) {
    if (e == NULL) {
        return;
    }
    if (e->has_thread) {
        atomic_store(&e->should_stop, true);
        pthread_join(e->thread, NULL);
        e->has_thread = false;
    }
    pthread_mutex_lock(&e->lock);
    // Strict hardware lifetime invariant: mic, speaker, camera ALWAYS closed on stop.
    call_close_camera_locked(e);
    call_close_mic_locked(e);
    call_close_speaker_locked(e);
    plat_socket_close(e->udp_fd);
    e->udp_fd = -1;
    e->local_udp_port = 0;
    media_crypto_destroy(&e->crypto);
    if (e->opus_enc != NULL) {
        opus_encoder_destroy(e->opus_enc);
        e->opus_enc = NULL;
    }
    if (e->opus_dec != NULL) {
        opus_decoder_destroy(e->opus_dec);
        e->opus_dec = NULL;
    }
    call_video_enc_destroy(&e->vid_enc);
    call_video_dec_destroy(&e->vid_dec);
    call_video_reasm_reset(&e->vid_reasm);
    jitter_reset(&e->jitter);
    call_dsp_reset(&e->dsp);
    crypto_wipe(e->relay_token, sizeof(e->relay_token));
    e->state = CALL_STATE_IDLE;
    e->call_id = 0;
    e->is_muted = false;
    e->cam_desired = false;
    e->using_relay = false;
    e->has_direct_peer = false;
    e->has_relay_addr = false;
    e->is_local_speaking = false;
    e->is_remote_speaking = false;
    e->local_level = 0.0f;
    e->remote_level = 0.0f;
    e->rtt_ms = 0;
    e->loss_permille = 0;
    e->jitter_ms = 0;
    e->safety_code[0] = '\0';
    e->local_video.width = 0;
    e->local_video.height = 0;
    e->remote_video.width = 0;
    e->remote_video.height = 0;
    e->remote_video.updated_ms = 0;
    e->want_reopen_mic = false;
    e->want_reopen_speaker = false;
    screen_capture_close(&e->screen_cap);
    e->screen_enabled = false;
    e->want_reopen_cam = false;
    pthread_mutex_unlock(&e->lock);
}

void call_engine_destroy(CallEngine **engine) {
    if (engine == NULL || *engine == NULL) {
        return;
    }
    CallEngine *e = *engine;
    call_engine_stop(e);
    bigbuf_free(e->local_video.i420);
    bigbuf_free(e->remote_video.i420);
    bigbuf_free(e->vid_scratch_i420);
    bigbuf_free(e->vid_scratch_pkt);
    bigbuf_free(e->blur_scratch);
    pthread_mutex_destroy(&e->lock);
    free(e);
    *engine = NULL;
}

static ErrCode call_prepare_role(CallEngine *e, CryptoRole role, CallState next_state,
                                 bool relay_only, uint8_t out_pubkey[PROTO_KEY_BYTES],
                                 uint32_t *out_local_ip_be, uint16_t *out_udp_port) {
    if (e == NULL || out_pubkey == NULL || out_local_ip_be == NULL || out_udp_port == NULL) {
        return ERR_INVALID_ARG;
    }
    call_engine_stop(e);
    pthread_mutex_lock(&e->lock);
    ErrCode err = call_open_udp_locked(e);
    if (err == ERR_OK) {
        err = media_crypto_create(role, &e->crypto);
    }
    if (err == ERR_OK) {
        e->state = next_state;
        e->relay_only = relay_only;
        media_crypto_public_key(e->crypto, out_pubkey);
        // Privacy mitigation: never advertise IP or port when relay_only is enabled.
        *out_local_ip_be = 0u;
        *out_udp_port = relay_only ? 0u : e->local_udp_port;
    }
    pthread_mutex_unlock(&e->lock);
    if (err != ERR_OK) {
        call_engine_stop(e);
    }
    return err;
}

ErrCode call_engine_prepare_outgoing(CallEngine *engine, bool relay_only,
                                     uint8_t out_pubkey[PROTO_KEY_BYTES],
                                     uint32_t *out_local_ip_be, uint16_t *out_udp_port) {
    return call_prepare_role(engine, CRYPTO_ROLE_CLIENT, CALL_STATE_OUTGOING, relay_only,
                             out_pubkey, out_local_ip_be, out_udp_port);
}

ErrCode call_engine_prepare_answer(CallEngine *engine, bool relay_only,
                                   uint8_t out_pubkey[PROTO_KEY_BYTES],
                                   uint32_t *out_local_ip_be, uint16_t *out_udp_port) {
    return call_prepare_role(engine, CRYPTO_ROLE_SERVER, CALL_STATE_INCOMING, relay_only,
                             out_pubkey, out_local_ip_be, out_udp_port);
}

static ErrCode call_init_codecs_locked(CallEngine *e) {
    int opus_err = OPUS_OK;
    e->opus_enc = opus_encoder_create((opus_int32)CALL_AUDIO_RATE, (int)CALL_AUDIO_CHANNELS,
                                      OPUS_APPLICATION_VOIP, &opus_err);
    if (e->opus_enc == NULL || opus_err != OPUS_OK) {
        return ERR_IO;
    }
    opus_encoder_ctl(e->opus_enc, OPUS_SET_BITRATE(CALL_OPUS_BITRATE));
    opus_encoder_ctl(e->opus_enc, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(e->opus_enc, OPUS_SET_PACKET_LOSS_PERC(10));

    e->opus_dec = opus_decoder_create((opus_int32)CALL_AUDIO_RATE, (int)CALL_AUDIO_CHANNELS,
                                      &opus_err);
    if (e->opus_dec == NULL || opus_err != OPUS_OK) {
        return ERR_IO;
    }
    // Video codecs are optional: voice calls still succeed even without VP8.
    (void)call_video_enc_create(CALL_VIDEO_ENC_W, CALL_VIDEO_ENC_H, &e->vid_enc);
    (void)call_video_dec_create(&e->vid_dec);
    call_video_reasm_reset(&e->vid_reasm);
    jitter_init(&e->jitter);
    call_dsp_init(&e->dsp);
    return ERR_OK;
}

ErrCode call_engine_start_active(CallEngine *e, const CallActiveParams *params) {
    if (e == NULL || params == NULL || params->call_id == 0) {
        return ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&e->lock);
    if (e->crypto == NULL || e->udp_fd < 0) {
        pthread_mutex_unlock(&e->lock);
        return ERR_INVALID_ARG;
    }
    ErrCode err = media_crypto_derive(e->crypto, params->call_id, params->peer_pubkey);
    if (err == ERR_OK) {
        err = call_init_codecs_locked(e);
    }
    if (err != ERR_OK) {
        pthread_mutex_unlock(&e->lock);
        call_engine_stop(e);
        return err;
    }
    e->call_id = params->call_id;
    e->relay_only = params->relay_only;
    e->cam_desired = params->want_video;
    memcpy(e->relay_token, params->relay_token, PROTO_RELAY_TOKEN_BYTES);
    e->has_relay_addr = call_resolve_ipv4(params->hub_host, params->relay_udp_port, &e->relay_addr);
    e->has_direct_peer = !params->relay_only && params->peer_ip_be != 0 && params->peer_udp_port != 0;
    if (e->has_direct_peer) {
        memset(&e->direct_addr, 0, sizeof(e->direct_addr));
        e->direct_addr.sin_family = AF_INET;
        e->direct_addr.sin_addr.s_addr = htonl(params->peer_ip_be);
        e->direct_addr.sin_port = htons(params->peer_udp_port);
    }
    e->using_relay = params->relay_only || !e->has_direct_peer;
    media_crypto_safety_code(e->crypto, e->safety_code);
    e->audio_seq = 0;
    e->video_frame_id = 0;
    e->last_direct_rx_ms = 0;
    e->state = CALL_STATE_ACTIVE;

    // Open hardware strictly now that state == CALL_STATE_ACTIVE.
    call_open_mic_locked(e);
    call_open_speaker_locked(e);
    if (e->cam_desired) {
        call_open_camera_locked(e);
    }
    atomic_store(&e->should_stop, false);
    if (pthread_create(&e->thread, NULL, call_thread_main, e) != 0) {
        pthread_mutex_unlock(&e->lock);
        call_engine_stop(e);
        return ERR_THREAD;
    }
    e->has_thread = true;
    pthread_mutex_unlock(&e->lock);
    return ERR_OK;
}

void call_engine_set_muted(CallEngine *e, bool is_muted) {
    if (e == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    e->is_muted = is_muted;
    if (is_muted) {
        e->is_local_speaking = false;
        e->local_level = 0.0f;
    }
    pthread_mutex_unlock(&e->lock);
}

void call_engine_set_camera(CallEngine *e, bool enabled) {
    if (e == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    e->cam_desired = enabled;
    if (e->state == CALL_STATE_ACTIVE) {
        if (!enabled) {
            // Immediately release camera hardware so the OS indicator light turns off.
            call_close_camera_locked(e);
        } else {
            e->want_reopen_cam = true;
        }
    }
    pthread_mutex_unlock(&e->lock);
}

void call_engine_set_relay_only(CallEngine *e, bool relay_only) {
    if (e == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    e->relay_only = relay_only;
    if (relay_only && e->state == CALL_STATE_ACTIVE) {
        e->using_relay = true;
    }
    pthread_mutex_unlock(&e->lock);
}

void call_engine_set_screen_share(CallEngine *e, bool enabled) {
    if (e == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    if (!enabled) {
        screen_capture_close(&e->screen_cap);
        e->screen_enabled = false;
    } else if (e->state == CALL_STATE_ACTIVE && !e->screen_enabled) {
        if (!screen_capture_has_permission() && !screen_capture_request_permission()) {
            call_set_notice_locked(e, "Allow Screen Recording in System Settings, then restart Clack.");
        } else {
            ScreenCapture *cap = NULL;
            ErrCode err = screen_capture_open(0u, false, CALL_VIDEO_ENC_W, CALL_VIDEO_ENC_H, &cap);
            if (err == ERR_OK) {
                e->screen_cap = cap;
                e->screen_enabled = true;
                e->want_keyframe = true;
            } else {
                call_set_notice_locked(e, "Could not start screen sharing.");
            }
        }
    }
    pthread_mutex_unlock(&e->lock);
    call_notify_ui(e);
}

void call_engine_set_blur(CallEngine *e, bool enabled) {
    if (e == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    e->blur_enabled = enabled;
    pthread_mutex_unlock(&e->lock);
}

// ===========================================================================
// Device enumeration & hot-plug
// ===========================================================================

static void call_add_device(CallDeviceInfo *list, uint32_t *count, uint32_t id, const char *name) {
    if (*count >= CALL_MAX_DEVICES) {
        return;
    }
    list[*count].id = id;
    snprintf(list[*count].name, sizeof(list[*count].name), "%s",
             (name != NULL && name[0] != '\0') ? name : "Unknown device");
    (*count)++;
}

void call_engine_list_devices(CallDeviceList *out) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    call_add_device(out->mics, &out->mic_count, 0u, "System Default Microphone");
    call_add_device(out->speakers, &out->speaker_count, 0u, "System Default Speaker");
    call_add_device(out->cameras, &out->camera_count, 0u, "System Default Camera");

    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
    if ((SDL_WasInit(SDL_INIT_CAMERA) & SDL_INIT_CAMERA) == 0) {
        SDL_InitSubSystem(SDL_INIT_CAMERA);
    }
    int count = 0;
    SDL_AudioDeviceID *mics = SDL_GetAudioRecordingDevices(&count);
    for (int i = 0; mics != NULL && i < count; i++) {
        call_add_device(out->mics, &out->mic_count, (uint32_t)mics[i],
                        SDL_GetAudioDeviceName(mics[i]));
    }
    SDL_free(mics);

    count = 0;
    SDL_AudioDeviceID *spks = SDL_GetAudioPlaybackDevices(&count);
    for (int i = 0; spks != NULL && i < count; i++) {
        call_add_device(out->speakers, &out->speaker_count, (uint32_t)spks[i],
                        SDL_GetAudioDeviceName(spks[i]));
    }
    SDL_free(spks);

    count = 0;
    SDL_CameraID *cams = SDL_GetCameras(&count);
    for (int i = 0; cams != NULL && i < count; i++) {
        call_add_device(out->cameras, &out->camera_count, (uint32_t)cams[i],
                        SDL_GetCameraName(cams[i]));
    }
    SDL_free(cams);
}

void call_engine_select_devices(CallEngine *e, uint32_t mic_id, uint32_t speaker_id,
                                uint32_t cam_id) {
    if (e == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    bool mic_changed = e->pref_mic_id != mic_id;
    bool spk_changed = e->pref_speaker_id != speaker_id;
    bool cam_changed = e->pref_cam_id != cam_id;
    e->pref_mic_id = mic_id;
    e->pref_speaker_id = speaker_id;
    e->pref_cam_id = cam_id;
    if (e->state == CALL_STATE_ACTIVE) {
        if (mic_changed) {
            e->want_reopen_mic = true;
        }
        if (spk_changed) {
            e->want_reopen_speaker = true;
        }
        if (cam_changed && e->cam_desired) {
            e->want_reopen_cam = true;
        }
    }
    pthread_mutex_unlock(&e->lock);
}

void call_engine_selected_devices(const CallEngine *e, uint32_t *out_mic,
                                  uint32_t *out_speaker, uint32_t *out_cam) {
    if (e == NULL) {
        return;
    }
    CallEngine *mut = (CallEngine *)e;
    pthread_mutex_lock(&mut->lock);
    if (out_mic != NULL) {
        *out_mic = e->pref_mic_id;
    }
    if (out_speaker != NULL) {
        *out_speaker = e->pref_speaker_id;
    }
    if (out_cam != NULL) {
        *out_cam = e->pref_cam_id;
    }
    pthread_mutex_unlock(&mut->lock);
}

void call_engine_on_audio_device_removed(CallEngine *e, uint32_t device_id) {
    if (e == NULL || device_id == 0) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    if (e->pref_mic_id == device_id) {
        e->pref_mic_id = 0;
    }
    if (e->pref_speaker_id == device_id) {
        e->pref_speaker_id = 0;
    }
    if (e->state == CALL_STATE_ACTIVE) {
        if (e->mic_stream != NULL && e->active_mic_id == device_id) {
            call_close_mic_locked(e);
            e->want_reopen_mic = true;
            call_set_notice_locked(e, "Microphone disconnected - falling back to default.");
        }
        if (e->speaker_stream != NULL && e->active_speaker_id == device_id) {
            call_close_speaker_locked(e);
            e->want_reopen_speaker = true;
            call_set_notice_locked(e, "Speaker disconnected - falling back to default.");
        }
    }
    pthread_mutex_unlock(&e->lock);
    call_notify_ui(e);
}

void call_engine_on_camera_device_removed(CallEngine *e, uint32_t cam_id) {
    if (e == NULL || cam_id == 0) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    if (e->pref_cam_id == cam_id) {
        e->pref_cam_id = 0;
    }
    if (e->camera != NULL && e->active_cam_id == cam_id) {
        call_close_camera_locked(e);
        e->cam_desired = false;
        call_set_notice_locked(e, "Camera disconnected - switched to audio only.");
    }
    pthread_mutex_unlock(&e->lock);
    call_notify_ui(e);
}

void call_engine_on_camera_permission(CallEngine *e, bool approved) {
    if (e == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    if (!approved && e->camera != NULL) {
        call_close_camera_locked(e);
        e->cam_desired = false;
        call_set_notice_locked(e, "Camera permission denied - switched to audio only.");
    }
    pthread_mutex_unlock(&e->lock);
    call_notify_ui(e);
}

// ===========================================================================
// Telemetry & video frame access
// ===========================================================================

CallSnapshot call_engine_snapshot(const CallEngine *e) {
    CallSnapshot snap = {0};
    if (e == NULL) {
        return snap;
    }
    int64_t now = link_now_ms();
    CallEngine *mut = (CallEngine *)e;
    pthread_mutex_lock(&mut->lock);
    snap.state = e->state;
    snap.is_muted = e->is_muted;
    snap.cam_enabled = e->cam_enabled;
    snap.screen_enabled = e->screen_enabled;
    snap.blur_enabled = e->blur_enabled;
    snap.relay_only = e->relay_only;
    snap.using_relay = e->using_relay;
    snap.is_mic_hw_open = (e->mic_stream != NULL);
    snap.is_cam_hw_open = (e->camera != NULL);
    snap.is_local_speaking = e->is_local_speaking && !e->is_muted;
    snap.is_remote_speaking = e->is_remote_speaking;
    snap.local_level = e->local_level;
    snap.remote_level = e->remote_level;
    snap.rtt_ms = e->rtt_ms;
    snap.loss_permille = e->loss_permille;
    snap.jitter_ms = e->jitter_ms;
    snap.quality = call_compute_quality(e->rtt_ms, e->loss_permille, e->rtt_ms > 0);
    memcpy(snap.safety_code, e->safety_code, sizeof(snap.safety_code));
    snap.local_video_gen = e->local_video.generation;
    snap.remote_video_gen = e->remote_video.generation;
    snap.has_remote_video = e->remote_video.width > 0 &&
                            (now - e->remote_video.updated_ms) < CALL_REMOTE_VIDEO_STALE_MS;
    pthread_mutex_unlock(&mut->lock);
    return snap;
}

bool call_engine_pop_notice(CallEngine *e, char out[CALL_NOTICE_BYTES]) {
    if (e == NULL || out == NULL) {
        return false;
    }
    bool had = false;
    pthread_mutex_lock(&e->lock);
    if (e->has_notice) {
        memcpy(out, e->notice, CALL_NOTICE_BYTES);
        e->has_notice = false;
        e->notice[0] = '\0';
        had = true;
    }
    pthread_mutex_unlock(&e->lock);
    return had;
}

bool call_engine_copy_video_frame(CallEngine *e, bool is_local, uint32_t last_gen,
                                  uint8_t *out_i420, size_t out_cap, uint32_t *out_w,
                                  uint32_t *out_h, uint32_t *out_gen) {
    if (e == NULL || out_i420 == NULL || out_w == NULL || out_h == NULL || out_gen == NULL) {
        return false;
    }
    bool copied = false;
    pthread_mutex_lock(&e->lock);
    const VideoBuf *buf = is_local ? &e->local_video : &e->remote_video;
    if (buf->width > 0 && buf->height > 0 && buf->generation != last_gen) {
        size_t bytes = (size_t)buf->width * (size_t)buf->height * 3u / 2u;
        if (bytes <= out_cap) {
            memcpy(out_i420, buf->i420, bytes);
            *out_w = buf->width;
            *out_h = buf->height;
            *out_gen = buf->generation;
            copied = true;
        }
    }
    pthread_mutex_unlock(&e->lock);
    return copied;
}
