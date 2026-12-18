#ifndef CLACK_MEDIA_DECODE_H
#define CLACK_MEDIA_DECODE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

typedef struct {
    bool has_video;
    bool has_audio;
    uint32_t width;
    uint32_t height;
    uint32_t duration_ms;
} MediaInfo;

typedef struct {
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
} MediaImage;

#define MEDIA_MAX_THUMB_SIDE 2048u

void media_init(void);

ErrCode media_probe(ByteSlice data, MediaInfo *out_info);
ErrCode media_decode_thumbnail(ByteSlice data, uint32_t max_side, MediaImage *out_image);
void media_image_free(MediaImage *image);

AttachKind media_classify(ByteSlice data, MediaInfo *out_info);

#define MEDIA_EMOTE_MAX_FRAMES 64u

typedef enum {
    EMOTE_REJECT_NONE = 0,
    EMOTE_REJECT_FILE_SIZE,
    EMOTE_REJECT_DIMENSIONS,
    EMOTE_REJECT_FRAMES,
    EMOTE_REJECT_FORMAT,
    EMOTE_REJECT_TOO_COMPLEX,
} EmoteRejectKind;

typedef struct {
    EmoteRejectKind kind;
    uint32_t width;
    uint32_t height;
} EmoteReject;

typedef struct {
    uint8_t *pixels;
    uint32_t frame_px;
    uint32_t frame_count;
    uint16_t delays_ms[MEDIA_EMOTE_MAX_FRAMES];
    EmoteReject reject;
} MediaEmote;

ErrCode media_decode_emote(ByteSlice data, uint32_t frame_px, MediaEmote *out_emote);
void media_emote_free(MediaEmote *emote);

ErrCode media_prepare_emote(ByteSlice source, uint8_t **out_bytes, size_t *out_len, EmoteReject *out_reject);

void media_fit_size(uint32_t w, uint32_t h, uint32_t max_side, uint32_t *out_w, uint32_t *out_h);

#endif
