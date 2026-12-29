#ifndef CLACK_MEDIA_HUDDLE_MEDIA_H
#define CLACK_MEDIA_HUDDLE_MEDIA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/media_crypto.h"
#include "media/call_dsp.h"
#include "media/caption_engine.h"

typedef struct HuddleMedia HuddleMedia;

typedef struct {
    bool has_video;
    bool is_screen;
} HuddlePeerView;

typedef struct {
    bool has_new_frame;
    bool is_keyframe_wanted;
    bool should_ask_keyframe;
} HuddleReceived;

ErrCode huddle_media_create(uint64_t temporary_id, uint64_t self_user_id, HuddleMedia **out_media);
void huddle_media_destroy(HuddleMedia **media);

void huddle_media_public_key(HuddleMedia *media, uint8_t out_key[CRYPTO_PUBLIC_KEY_BYTES]);
ErrCode huddle_media_bind(HuddleMedia *media, uint64_t huddle_id);
ErrCode huddle_media_rotate(HuddleMedia *media);
ErrCode huddle_media_seal_key(HuddleMedia *media, const uint8_t peer_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                              uint8_t out_sealed[GROUP_MEDIA_SEALED_KEY_BYTES], uint32_t *out_epoch);
ErrCode huddle_media_install_key(HuddleMedia *media, uint64_t sender_id,
                                 const uint8_t sender_pubkey[CRYPTO_PUBLIC_KEY_BYTES],
                                 const uint8_t sealed[GROUP_MEDIA_SEALED_KEY_BYTES]);
void huddle_media_remove_peer(HuddleMedia *media, uint64_t user_id);

HuddlePeerView huddle_media_peer_view(HuddleMedia *media, uint64_t user_id);
uint64_t huddle_media_active_speaker(HuddleMedia *media);
bool huddle_media_copy_frame(HuddleMedia *media, uint64_t user_id, uint32_t last_gen, uint8_t *out_i420,
                             size_t out_cap, uint32_t *out_w, uint32_t *out_h, uint32_t *out_gen);

ErrCode huddle_media_seal(HuddleMedia *media, uint8_t flags, ByteSlice plain, uint8_t *out, size_t out_cap,
                          size_t *out_len);
ErrCode huddle_media_receive(HuddleMedia *media, ByteSlice datagram, int64_t now_ms, HuddleReceived *out);
void huddle_media_set_captions(HuddleMedia *media, CaptionEngine *captions);
bool huddle_media_mix(HuddleMedia *media, int64_t now_ms, int16_t out_pcm[CALL_AUDIO_FRAME_SAMPLES]);

#endif
