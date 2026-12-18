#ifndef CLACK_MEDIA_CALL_VIDEO_H
#define CLACK_MEDIA_CALL_VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "net/call_wire.h"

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

ErrCode call_video_enc_encode_i420(CallVideoEnc *enc, const uint8_t *y, const uint8_t *u,
                                   const uint8_t *v, int y_stride, int uv_stride,
                                   bool force_keyframe, uint8_t *out_buf, size_t out_cap,
                                   size_t *out_len, bool *out_is_keyframe);

ErrCode call_video_dec_create(CallVideoDec **out_dec);
void call_video_dec_destroy(CallVideoDec **dec);

ErrCode call_video_dec_decode(CallVideoDec *dec, const uint8_t *data, size_t len,
                              uint8_t *out_i420, size_t out_cap, uint32_t *out_w, uint32_t *out_h);

ErrCode call_video_scale_to_i420(int av_pix_fmt, const uint8_t *const src_planes[4],
                                 const int src_strides[4], int src_w, int src_h,
                                 uint32_t dst_w, uint32_t dst_h, uint8_t *dst_i420);

typedef struct {
    bool is_active;
    uint32_t frame_id;
    uint16_t frag_count;
    uint16_t received_count;
    uint16_t width;
    uint16_t height;
    bool is_keyframe;
    uint64_t frag_mask;
    uint16_t frag_lens[CALL_VIDEO_MAX_FRAGS];
    uint8_t frags[CALL_VIDEO_MAX_FRAGS][CALL_VIDEO_FRAG_MAX_BYTES];
} CallVideoReasm;

void call_video_reasm_reset(CallVideoReasm *r);

bool call_video_reasm_push(CallVideoReasm *r, uint32_t frame_id, uint16_t frag_idx,
                           uint16_t frag_count, uint16_t width, uint16_t height,
                           bool is_keyframe, const uint8_t *data, size_t len,
                           uint8_t *out_frame, size_t out_cap, size_t *out_len,
                           bool *out_dropped_prev);

#endif
