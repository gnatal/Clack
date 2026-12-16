#ifndef CLACK_MEDIA_AVATAR_H
#define CLACK_MEDIA_AVATAR_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "media/decode.h"

// Profile pictures (Part 5). SDL-free, so the hub links it too.
//
// Both ends crop and re-encode: the client so that it uploads a small square
// PNG instead of a 10 MB photo, the hub because it never trusts what a
// client sends. Re-encoding from decoded pixels is also what strips EXIF
// and every other metadata block (GPS position, camera serial, ...): only
// the pixels survive. CPU-heavy: worker threads only.

// The two sizes the hub serves (AVATAR_LARGE_PX, AVATAR_SMALL_PX).
typedef struct {
    uint8_t *large;  // Owned (bigbuf) PNG.
    size_t large_len;
    uint8_t *small;  // Owned (bigbuf) PNG.
    size_t small_len;
} AvatarRenditions;

// Decodes a still image (PNG, JPEG, GIF, WebP: sniffed, never trusted by
// name), at most max_bytes and max_side pixels on each side (checked before
// any pixel buffer exists), takes the largest centered square and scales it
// to out_px x out_px. ERR_UNSUPPORTED_FORMAT for anything else.
ErrCode media_avatar_crop(ByteSlice source, size_t max_bytes, uint32_t max_side, uint32_t out_px,
                          MediaImage *out_square);

// Part 20: interactive avatar cropper variant with explicit zoom ([1.0..4.0])
// and normalized pan ([-1.0..1.0]) offsets before scaling to out_px x out_px.
ErrCode media_avatar_crop_region(ByteSlice source, size_t max_bytes, uint32_t max_side, float zoom, float pan_x,
                                 float pan_y, uint32_t out_px, MediaImage *out_square);

// Hub side: source (at most AVATAR_MAX_SOURCE_BYTES / AVATAR_MAX_SOURCE_SIDE)
// -> both renditions as fresh PNGs, each at most AVATAR_MAX_BYTES.
ErrCode media_avatar_normalize(ByteSlice source, AvatarRenditions *out);
void media_avatar_renditions_free(AvatarRenditions *renditions);

// Encodes RGBA pixels as a PNG in memory. *out_bytes is owned (bigbuf_free).
ErrCode media_encode_png(const MediaImage *image, uint8_t **out_bytes, size_t *out_len);

// Makes everything outside the inscribed circle transparent, with a
// one-pixel anti-aliased edge (avatars are drawn as circles). Square only.
void media_image_mask_circle(MediaImage *image);

#endif
