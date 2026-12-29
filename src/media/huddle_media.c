#include "media/huddle_media.h"

#include <opus.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "media/call_video.h"
#include "net/call_wire.h"
#include "net/jitter.h"

#define HUDDLE_FRAME_MAX_BYTES  ((size_t)CALL_VIDEO_MAX_W * (size_t)CALL_VIDEO_MAX_H * 3u / 2u)
#define HUDDLE_VIDEO_STALE_MS   3000ll
#define HUDDLE_KEYFRAME_GAP_MS  500ll
#define HUDDLE_LEVEL_TO_RMS     0.2f

typedef struct {
    bool is_used;
    bool is_leaving;
    uint64_t user_id;
    OpusDecoder *opus;
    CallVideoDec *video;
    CallVideoReasm *reasm;
    uint8_t *i420;
    uint32_t width;
    uint32_t height;
    uint32_t generation;
    int64_t updated_ms;
    bool is_screen;
} HuddlePeer;

struct HuddleMedia {
    pthread_mutex_t lock;
    GroupMediaCrypto *crypto;
    HuddlePeer peers[GROUP_MEDIA_MAX_PEERS];
    uint64_t active_speaker_id;
    int64_t mixed_ms;
    MultiJitterPool *jitter;
    uint8_t *frame_scratch;
    uint8_t *packet_scratch;
    int64_t keyframe_asked_ms;
    int64_t keyframe_served_ms;
    CaptionEngine *captions;
};

static uint16_t hm_get_u16(const uint8_t *in) {
    return (uint16_t)(((unsigned)in[0] << 8) | in[1]);
}

static uint32_t hm_get_u32(const uint8_t *in) {
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) | ((uint32_t)in[2] << 8) | (uint32_t)in[3];
}

static void hm_peer_free(HuddlePeer *peer) {
    if (peer->opus != NULL) {
        opus_decoder_destroy(peer->opus);
    }
    call_video_dec_destroy(&peer->video);
    free(peer->reasm);
    bigbuf_free(peer->i420);
    memset(peer, 0, sizeof(*peer));
}

static HuddlePeer *hm_find_locked(HuddleMedia *m, uint64_t user_id) {
    for (uint32_t i = 0; i < GROUP_MEDIA_MAX_PEERS; i++) {
        HuddlePeer *peer = &m->peers[i];
        if (peer->is_used && !peer->is_leaving && peer->user_id == user_id) {
            return peer;
        }
    }
    return NULL;
}

static HuddlePeer *hm_find_or_add_locked(HuddleMedia *m, uint64_t user_id) {
    HuddlePeer *peer = hm_find_locked(m, user_id);
    for (uint32_t i = 0; peer == NULL && i < GROUP_MEDIA_MAX_PEERS; i++) {
        if (!m->peers[i].is_used) {
            peer = &m->peers[i];
            peer->is_used = true;
            peer->user_id = user_id;
        }
    }
    return peer;
}

static void hm_drop_leaving_peers(HuddleMedia *m) {
    pthread_mutex_lock(&m->lock);
    for (uint32_t i = 0; i < GROUP_MEDIA_MAX_PEERS; i++) {
        if (m->peers[i].is_used && m->peers[i].is_leaving) {
            multi_jitter_remove(m->jitter, m->peers[i].user_id);
            caption_engine_end_speaker(m->captions, m->peers[i].user_id);
            hm_peer_free(&m->peers[i]);
        }
    }
    pthread_mutex_unlock(&m->lock);
}

ErrCode huddle_media_create(uint64_t temporary_id, uint64_t self_user_id, HuddleMedia **out_media) {
    if (out_media == NULL) {
        return ERR_INVALID_ARG;
    }
    HuddleMedia *m = calloc(1, sizeof(*m));
    if (m == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (pthread_mutex_init(&m->lock, NULL) != 0) {
        free(m);
        return ERR_THREAD;
    }
    m->keyframe_asked_ms = -HUDDLE_KEYFRAME_GAP_MS;
    m->keyframe_served_ms = -HUDDLE_KEYFRAME_GAP_MS;
    ErrCode err = group_media_crypto_create(temporary_id, self_user_id, &m->crypto);
    if (err == ERR_OK) {
        err = multi_jitter_create(&m->jitter);
    }
    if (err == ERR_OK) {
        m->frame_scratch = bigbuf_alloc(HUDDLE_FRAME_MAX_BYTES);
        m->packet_scratch = bigbuf_alloc(CALL_VIDEO_MAX_FRAME_BYTES);
        err = (m->frame_scratch != NULL && m->packet_scratch != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    }
    if (err != ERR_OK) {
        huddle_media_destroy(&m);
        return err;
    }
    *out_media = m;
    return ERR_OK;
}

void huddle_media_destroy(HuddleMedia **media) {
    if (media == NULL || *media == NULL) {
        return;
    }
    HuddleMedia *m = *media;
    for (uint32_t i = 0; i < GROUP_MEDIA_MAX_PEERS; i++) {
        hm_peer_free(&m->peers[i]);
    }
    group_media_crypto_destroy(&m->crypto);
    multi_jitter_destroy(&m->jitter);
    bigbuf_free(m->frame_scratch);
    bigbuf_free(m->packet_scratch);
    pthread_mutex_destroy(&m->lock);
    free(m);
    *media = NULL;
}

void huddle_media_public_key(HuddleMedia *m, uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]) {
    pthread_mutex_lock(&m->lock);
    group_media_crypto_public_key(m->crypto, out_key);
    pthread_mutex_unlock(&m->lock);
}

ErrCode huddle_media_bind(HuddleMedia *m, uint64_t huddle_id) {
    pthread_mutex_lock(&m->lock);
    ErrCode err = group_media_crypto_bind(m->crypto, huddle_id);
    pthread_mutex_unlock(&m->lock);
    return err;
}

ErrCode huddle_media_rotate(HuddleMedia *m) {
    pthread_mutex_lock(&m->lock);
    ErrCode err = group_media_crypto_rotate(m->crypto);
    pthread_mutex_unlock(&m->lock);
    return err;
}

ErrCode huddle_media_seal_key(HuddleMedia *m, const uint8_t peer_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                              uint8_t out_sealed[GROUP_MEDIA_SEALED_KEY_BYTES], uint32_t *out_epoch) {
    pthread_mutex_lock(&m->lock);
    *out_epoch = group_media_crypto_epoch(m->crypto);
    ErrCode err = group_media_crypto_seal_key(m->crypto, peer_pubkey, out_sealed);
    pthread_mutex_unlock(&m->lock);
    return err;
}

ErrCode huddle_media_install_key(HuddleMedia *m, uint64_t sender_id,
                                 const uint8_t sender_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                                 const uint8_t sealed[GROUP_MEDIA_SEALED_KEY_BYTES]) {
    pthread_mutex_lock(&m->lock);
    ErrCode err = group_media_crypto_install_peer_key(m->crypto, sender_id, sender_pubkey, sealed);
    pthread_mutex_unlock(&m->lock);
    return err;
}

void huddle_media_remove_peer(HuddleMedia *m, uint64_t user_id) {
    pthread_mutex_lock(&m->lock);
    group_media_crypto_remove_peer(m->crypto, user_id);
    HuddlePeer *peer = hm_find_locked(m, user_id);
    if (peer != NULL) {
        peer->is_leaving = true;
    }
    pthread_mutex_unlock(&m->lock);
}

HuddlePeerView huddle_media_peer_view(HuddleMedia *m, uint64_t user_id) {
    HuddlePeerView view = {0};
    pthread_mutex_lock(&m->lock);
    const HuddlePeer *peer = hm_find_locked(m, user_id);
    if (peer != NULL) {
        view.has_video = peer->width > 0 && m->mixed_ms - peer->updated_ms < HUDDLE_VIDEO_STALE_MS;
        view.is_screen = view.has_video && peer->is_screen;
    }
    pthread_mutex_unlock(&m->lock);
    return view;
}

uint64_t huddle_media_active_speaker(HuddleMedia *m) {
    pthread_mutex_lock(&m->lock);
    uint64_t user_id = m->active_speaker_id;
    pthread_mutex_unlock(&m->lock);
    return user_id;
}

bool huddle_media_copy_frame(HuddleMedia *m, uint64_t user_id, uint32_t last_gen, uint8_t *out_i420,
                             size_t out_cap, uint32_t *out_w, uint32_t *out_h, uint32_t *out_gen) {
    bool is_copied = false;
    pthread_mutex_lock(&m->lock);
    const HuddlePeer *peer = hm_find_locked(m, user_id);
    if (peer != NULL && peer->width > 0 && peer->generation != last_gen) {
        size_t bytes = (size_t)peer->width * (size_t)peer->height * 3u / 2u;
        if (bytes <= out_cap) {
            memcpy(out_i420, peer->i420, bytes);
            *out_w = peer->width;
            *out_h = peer->height;
            *out_gen = peer->generation;
            is_copied = true;
        }
    }
    pthread_mutex_unlock(&m->lock);
    return is_copied;
}

ErrCode huddle_media_seal(HuddleMedia *m, uint8_t flags, ByteSlice plain, uint8_t *out, size_t out_cap,
                          size_t *out_len) {
    pthread_mutex_lock(&m->lock);
    ErrCode err = group_media_crypto_seal(m->crypto, flags, plain, out, out_cap, out_len);
    pthread_mutex_unlock(&m->lock);
    return err;
}

static bool hm_publish_frame(HuddleMedia *m, HuddlePeer *peer, uint32_t w, uint32_t h, bool is_screen,
                             int64_t now_ms) {
    size_t bytes = (size_t)w * (size_t)h * 3u / 2u;
    if (w == 0 || h == 0 || bytes > HUDDLE_FRAME_MAX_BYTES) {
        return false;
    }
    pthread_mutex_lock(&m->lock);
    if (peer->i420 == NULL) {
        peer->i420 = bigbuf_alloc(HUDDLE_FRAME_MAX_BYTES);
    }
    bool is_stored = peer->i420 != NULL;
    if (is_stored) {
        memcpy(peer->i420, m->frame_scratch, bytes);
        peer->width = w;
        peer->height = h;
        peer->generation++;
        peer->updated_ms = now_ms;
        peer->is_screen = is_screen;
    }
    pthread_mutex_unlock(&m->lock);
    return is_stored;
}

static bool hm_ready_for_video(HuddlePeer *peer) {
    if (peer->reasm == NULL) {
        peer->reasm = calloc(1, sizeof(*peer->reasm));
    }
    if (peer->video == NULL) {
        (void)call_video_dec_create(&peer->video);
    }
    return peer->reasm != NULL && peer->video != NULL;
}

static void hm_receive_video(HuddleMedia *m, HuddlePeer *peer, uint8_t flags, ByteSlice plain, int64_t now_ms,
                             HuddleReceived *out) {
    if (plain.len <= CALL_MEDIA_VIDEO_HDR_BYTES || !hm_ready_for_video(peer)) {
        return;
    }
    const uint8_t *p = plain.ptr;
    size_t frame_len = 0;
    bool has_lost_frame = false;
    bool is_complete = call_video_reasm_push(
        peer->reasm, hm_get_u32(&p[5]), hm_get_u16(&p[9]), hm_get_u16(&p[11]), hm_get_u16(&p[13]),
        hm_get_u16(&p[15]), p[17] != 0, &p[CALL_MEDIA_VIDEO_HDR_BYTES], plain.len - CALL_MEDIA_VIDEO_HDR_BYTES,
        m->packet_scratch, CALL_VIDEO_MAX_FRAME_BYTES, &frame_len, &has_lost_frame);
    bool needs_keyframe = has_lost_frame;
    if (is_complete && frame_len > 0) {
        uint32_t w = 0;
        uint32_t h = 0;
        ErrCode err = call_video_dec_decode(peer->video, m->packet_scratch, frame_len, m->frame_scratch,
                                            HUDDLE_FRAME_MAX_BYTES, &w, &h);
        out->has_new_frame = err == ERR_OK &&
                             hm_publish_frame(m, peer, w, h, (flags & MEDIA_FLAG_SCREEN) != 0, now_ms);
        needs_keyframe = needs_keyframe || !out->has_new_frame;
    }
    if (needs_keyframe && now_ms - m->keyframe_asked_ms >= HUDDLE_KEYFRAME_GAP_MS) {
        m->keyframe_asked_ms = now_ms;
        out->should_ask_keyframe = true;
    }
}

static void hm_receive_audio(HuddleMedia *m, const HuddlePeer *peer, ByteSlice plain, int64_t now_ms) {
    if (plain.len <= CALL_MEDIA_AUDIO_HDR_BYTES) {
        return;
    }
    (void)multi_jitter_push(m->jitter, peer->user_id, hm_get_u32(&plain.ptr[5]), hm_get_u32(&plain.ptr[1]),
                            &plain.ptr[CALL_MEDIA_AUDIO_HDR_BYTES], plain.len - CALL_MEDIA_AUDIO_HDR_BYTES, now_ms);
}

ErrCode huddle_media_receive(HuddleMedia *m, ByteSlice datagram, int64_t now_ms, HuddleReceived *out) {
    memset(out, 0, sizeof(*out));
    hm_drop_leaving_peers(m);
    uint8_t plain[MEDIA_CRYPTO_MAX_PAYLOAD];
    size_t len = 0;
    uint64_t sender_id = 0;
    uint8_t flags = 0;
    HuddlePeer *peer = NULL;
    pthread_mutex_lock(&m->lock);
    ErrCode err = group_media_crypto_open(m->crypto, datagram, &sender_id, &flags, NULL, NULL, plain,
                                          sizeof(plain), &len);
    if (err == ERR_OK) {
        peer = hm_find_or_add_locked(m, sender_id);
    }
    pthread_mutex_unlock(&m->lock);
    if (err != ERR_OK) {
        return err;
    }
    if (peer == NULL) {
        return ERR_LIMIT_REACHED;
    }
    if (len < CALL_MEDIA_HDR_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    if (plain[0] == (uint8_t)CALL_MEDIA_AUDIO) {
        hm_receive_audio(m, peer, bytes_make(plain, len), now_ms);
    } else if (plain[0] == (uint8_t)CALL_MEDIA_VIDEO_FRAG) {
        hm_receive_video(m, peer, flags, bytes_make(plain, len), now_ms, out);
    } else if (plain[0] == (uint8_t)CALL_MEDIA_KEYFRAME_REQ &&
               now_ms - m->keyframe_served_ms >= HUDDLE_KEYFRAME_GAP_MS) {
        m->keyframe_served_ms = now_ms;
        out->is_keyframe_wanted = true;
    }
    return ERR_OK;
}

static bool hm_decode_audio(HuddleMedia *m, HuddlePeer *peer, int16_t pcm[CALL_AUDIO_FRAME_SAMPLES]) {
    uint8_t packet[JITTER_MAX_PACKET_BYTES];
    size_t len = 0;
    JitterPopResult popped = multi_jitter_pop(m->jitter, peer->user_id, packet, sizeof(packet), &len);
    if (popped == JITTER_POP_EMPTY) {
        return false;
    }
    if (peer->opus == NULL) {
        int opus_err = OPUS_OK;
        peer->opus = opus_decoder_create((opus_int32)CALL_AUDIO_RATE, (int)CALL_AUDIO_CHANNELS, &opus_err);
    }
    if (peer->opus == NULL) {
        return false;
    }
    bool is_concealed = popped == JITTER_POP_PLC;
    int samples = opus_decode(peer->opus, is_concealed ? NULL : packet, is_concealed ? 0 : (opus_int32)len, pcm,
                              (int)CALL_AUDIO_FRAME_SAMPLES, 0);
    return samples == (int)CALL_AUDIO_FRAME_SAMPLES;
}

void huddle_media_set_captions(HuddleMedia *m, CaptionEngine *captions) {
    if (m == NULL) {
        return;
    }
    pthread_mutex_lock(&m->lock);
    m->captions = captions;
    pthread_mutex_unlock(&m->lock);
}

static void hm_caption_frame(HuddleMedia *m, uint64_t user_id, const int16_t *frame) {
    pthread_mutex_lock(&m->lock);
    caption_engine_push(m->captions, user_id, frame);
    pthread_mutex_unlock(&m->lock);
}

bool huddle_media_mix(HuddleMedia *m, int64_t now_ms, int16_t out_pcm[CALL_AUDIO_FRAME_SAMPLES]) {
    int32_t sum[CALL_AUDIO_FRAME_SAMPLES] = {0};
    hm_drop_leaving_peers(m);
    for (uint32_t i = 0; i < GROUP_MEDIA_MAX_PEERS; i++) {
        HuddlePeer *peer = &m->peers[i];
        int16_t pcm[CALL_AUDIO_FRAME_SAMPLES];
        if (!peer->is_used) {
            continue;
        }
        bool has_audio = hm_decode_audio(m, peer, pcm);
        float rms = has_audio ? call_dsp_frame_level(pcm) * HUDDLE_LEVEL_TO_RMS : 0.0f;
        multi_jitter_set_level(m->jitter, peer->user_id, rms, now_ms);
        hm_caption_frame(m, peer->user_id, has_audio ? pcm : NULL);
        for (uint32_t s = 0; has_audio && s < CALL_AUDIO_FRAME_SAMPLES; s++) {
            sum[s] += pcm[s];
        }
    }
    for (uint32_t s = 0; s < CALL_AUDIO_FRAME_SAMPLES; s++) {
        int32_t v = (sum[s] > INT16_MAX) ? INT16_MAX : sum[s];
        out_pcm[s] = (int16_t)((v < INT16_MIN) ? INT16_MIN : v);
    }
    uint64_t speaker_id = multi_jitter_active_speaker(m->jitter, now_ms);
    pthread_mutex_lock(&m->lock);
    bool is_changed = speaker_id != m->active_speaker_id;
    m->active_speaker_id = speaker_id;
    m->mixed_ms = now_ms;
    pthread_mutex_unlock(&m->lock);
    return is_changed;
}
