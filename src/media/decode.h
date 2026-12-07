#ifndef CLACK_MEDIA_DECODE_H
#define CLACK_MEDIA_DECODE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

// Probing and thumbnail decoding of attachment bytes with FFmpeg (via the
// hardened source in ff_source.c). Every input is treated as hostile: a
// corrupted, truncated or malicious file yields an ErrCode, never a crash
// (see tests/unit/test_media_decode.c and tests/fuzz/).
//
// CPU-heavy: call from worker threads only.

typedef struct {
    bool has_video;        // A real picture stream (not MP3 cover art).
    bool has_audio;
    uint32_t width;        // Of the video stream, when has_video.
    uint32_t height;
    uint32_t duration_ms;  // 0 when unknown.
} MediaInfo;

// RGBA8888 pixels, rows packed (pitch = width * 4). Owned (bigbuf): media_image_free.
typedef struct {
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
} MediaImage;

// Largest thumbnail side we produce, whatever the caller asks for.
#define MEDIA_MAX_THUMB_SIDE 2048u

// Once at startup, before any other media function: keeps FFmpeg's own
// logging down to real errors (it would otherwise describe every file).
void media_init(void);

ErrCode media_probe(ByteSlice data, MediaInfo *out_info);
// First picture of an image or video, scaled down (never up) to fit within
// max_side x max_side, aspect ratio kept.
ErrCode media_decode_thumbnail(ByteSlice data, uint32_t max_side, MediaImage *out_image);
void media_image_free(MediaImage *image);

// The kind to present an attachment as: what the bytes look like
// (media_sniff), confirmed by a successful probe; ATTACH_KIND_FILE otherwise.
// Fills *out_info when not NULL.
AttachKind media_classify(ByteSlice data, MediaInfo *out_info);

// --- Custom emotes (Part 4) ---------------------------------------------

#define MEDIA_EMOTE_MAX_FRAMES 64u  // Matches EMOTE_MAX_FRAMES.

// All frames of an emote, each scaled into a frame_px square (centered,
// transparent margins), side by side in one RGBA strip:
// width = frame_px * frame_count, height = frame_px, packed rows.
// Which emote limit a file broke, so the person adding it can be told
// exactly what to fix (media_decode_emote fills it on failure).
typedef enum {
    EMOTE_REJECT_NONE = 0,
    EMOTE_REJECT_FILE_SIZE,    // Empty or over the byte limit (EMOTE_MAX_[SOURCE_]BYTES).
    EMOTE_REJECT_DIMENSIONS,   // Over the side limit: width/height say how big.
    EMOTE_REJECT_FRAMES,       // Over the frame limit.
    EMOTE_REJECT_FORMAT,       // Not a decodable PNG, APNG, JPEG, GIF or WebP.
    EMOTE_REJECT_TOO_COMPLEX,  // Still over EMOTE_MAX_BYTES after shrinking.
} EmoteRejectKind;

typedef struct {
    EmoteRejectKind kind;
    uint32_t width;   // EMOTE_REJECT_DIMENSIONS only.
    uint32_t height;
} EmoteReject;

typedef struct {
    uint8_t *pixels;  // Owned (bigbuf): media_emote_free.
    uint32_t frame_px;
    uint32_t frame_count;
    uint16_t delays_ms[MEDIA_EMOTE_MAX_FRAMES];
    EmoteReject reject;  // Why decoding failed; kind NONE on success.
} MediaEmote;

// Decodes a still or animated emote (PNG, APNG, GIF, WebP). The bytes are
// hostile: they must be at most EMOTE_MAX_BYTES, at most EMOTE_MAX_SIDE
// pixels on each side (checked before the decoder opens) and have at most
// EMOTE_MAX_FRAMES frames, else ERR_TOO_LARGE. Frame delays under 20 ms are
// shown as 100 ms (what browsers do; stops "0 ms" busy animations).
// On failure out_emote->reject says which limit was broken.
ErrCode media_decode_emote(ByteSlice data, uint32_t frame_px, MediaEmote *out_emote);
void media_emote_free(MediaEmote *emote);

// Turns an image the user picked (PNG, APNG, JPEG, GIF or WebP, at most
// EMOTE_MAX_SOURCE_BYTES, EMOTE_MAX_SOURCE_SIDE and EMOTE_MAX_SOURCE_FRAMES)
// into emote bytes every client accepts: fitted into EMOTE_MAX_SIDE (never
// upscaled), at most EMOTE_MAX_FRAMES frames evenly picked, re-encoded as
// PNG or APNG of at most EMOTE_MAX_BYTES, and verified with
// media_decode_emote. *out_bytes is owned by the caller (bigbuf_free). On
// failure out_reject says why. Slow (decode + encode): worker threads only.
ErrCode media_prepare_emote(ByteSlice source, uint8_t **out_bytes, size_t *out_len, EmoteReject *out_reject);

// Fits (w, h) inside max_side x max_side without upscaling; never returns 0.
void media_fit_size(uint32_t w, uint32_t h, uint32_t max_side, uint32_t *out_w, uint32_t *out_h);

#endif
