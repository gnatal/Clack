#ifndef CLACK_MEDIA_CALL_VIDEO_H
#define CLACK_MEDIA_CALL_VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "net/call_wire.h"

// Real-time VP8 video encoder, decoder, and UDP fragment reassembler for
// Part 6 video calls. SDL-free so it compiles into clack_media_codec and can
// be unit tested headlessly.
//
// Security bounds:
//   * Maximum decoded resolution capped at CALL_VIDEO_MAX_W x CALL_VIDEO_MAX_H
//     before allocating pixel buffers (prevents decompression bombs).
//   * Reassembled frame payload capped at CALL_VIDEO_MAX_FRAME_BYTES.

#define CALL_VIDEO_ENC_W           640u
#define CALL_VIDEO_ENC_H           360u
#define CALL_VIDEO_FPS             15u
#define CALL_VIDEO_BITRATE         450000
#define CALL_VIDEO_MAX_W           1280u
#define CALL_VIDEO_MAX_H           720u
#define CALL_VIDEO_MAX_FRAME_BYTES (CALL_VIDEO_MAX_FRAGS * CALL_VIDEO_FRAG_MAX_BYTES)

typedef struct CallVideoEnc CallVideoEnc;
typedef struct CallVideoDec CallVideoDec;

ErrCode call_video_enc_create(uint32_t width, uint32_t height, CallVideoEnc **out_enc);
void call_video_enc_destroy(CallVideoEnc **enc);

// Encodes one I420 frame (y_plane: w*h, u_plane: (w/2)*(h/2), v_plane: same).
// Writes compressed VP8 bitstream into out_buf. Sets *out_len = 0 if encoder
// buffered the frame.
ErrCode call_video_enc_encode_i420(CallVideoEnc *enc, const uint8_t *y, const uint8_t *u,
                                   const uint8_t *v, int y_stride, int uv_stride,
                                   bool force_keyframe, uint8_t *out_buf, size_t out_cap,
                                   size_t *out_len, bool *out_is_keyframe);

ErrCode call_video_dec_create(CallVideoDec **out_dec);
void call_video_dec_destroy(CallVideoDec **dec);

// Decodes one VP8 packet into caller-owned I420 buffer `out_i420` (must be at
// least CALL_VIDEO_MAX_W * CALL_VIDEO_MAX_H * 3 / 2 bytes).
ErrCode call_video_dec_decode(CallVideoDec *dec, const uint8_t *data, size_t len,
                              uint8_t *out_i420, size_t out_cap, uint32_t *out_w, uint32_t *out_h);

// Converts any pixel buffer (ABGR8888 / RGBA / BGRA / NV12 / YUY2 / I420)
// into a scaled I420 frame via libswscale. `av_pix_fmt` is an FFmpeg
// AVPixelFormat cast to int to keep FFmpeg headers out of this header.
ErrCode call_video_scale_to_i420(int av_pix_fmt, const uint8_t *const src_planes[4],
                                 const int src_strides[4], int src_w, int src_h,
                                 uint32_t dst_w, uint32_t dst_h, uint8_t *dst_i420);

// UDP video fragment reassembler (zero heap allocations).
typedef struct {
    bool is_active;
    uint32_t frame_id;
    uint16_t frag_count;
    uint16_t received_count;
    uint16_t width;
    uint16_t height;
    bool is_keyframe;
    uint64_t frag_mask;  // Supports up to 64 fragments.
    uint16_t frag_lens[CALL_VIDEO_MAX_FRAGS];
    uint8_t frags[CALL_VIDEO_MAX_FRAGS][CALL_VIDEO_FRAG_MAX_BYTES];
} CallVideoReasm;

void call_video_reasm_reset(CallVideoReasm *r);

// Pushes one fragment. Returns true when a complete frame is assembled into
// `out_frame` (out_cap >= CALL_VIDEO_MAX_FRAME_BYTES). Sets *out_dropped_prev
// true if an incomplete older frame had to be abandoned (caller should request
// a keyframe).
bool call_video_reasm_push(CallVideoReasm *r, uint32_t frame_id, uint16_t frag_idx,
                           uint16_t frag_count, uint16_t width, uint16_t height,
                           bool is_keyframe, const uint8_t *data, size_t len,
                           uint8_t *out_frame, size_t out_cap, size_t *out_len,
                           bool *out_dropped_prev);

#endif
