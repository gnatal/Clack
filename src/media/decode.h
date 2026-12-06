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

// Fits (w, h) inside max_side x max_side without upscaling; never returns 0.
void media_fit_size(uint32_t w, uint32_t h, uint32_t max_side, uint32_t *out_w, uint32_t *out_h);

#endif
