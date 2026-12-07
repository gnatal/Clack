#include "media/call_video.h"

#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"

struct CallVideoEnc {
    AVCodecContext *ctx;
    AVFrame *frame;
    AVPacket *pkt;
    uint32_t width;
    uint32_t height;
    int64_t pts;
};

struct CallVideoDec {
    AVCodecContext *ctx;
    AVFrame *frame;
    AVPacket *pkt;
    struct SwsContext *sws;
};

ErrCode call_video_enc_create(uint32_t width, uint32_t height, CallVideoEnc **out_enc) {
    if (out_enc == NULL || width < 16u || height < 16u || width > CALL_VIDEO_MAX_W ||
        height > CALL_VIDEO_MAX_H || (width & 1u) != 0 || (height & 1u) != 0) {
        return ERR_INVALID_ARG;
    }
    const AVCodec *codec = avcodec_find_encoder_by_name("libvpx");
    if (codec == NULL) {
        codec = avcodec_find_encoder(AV_CODEC_ID_VP8);
    }
    if (codec == NULL) {
        LOG_WARN("VP8 encoder (libvpx) not available");
        return ERR_UNSUPPORTED_FORMAT;
    }
    CallVideoEnc *enc = calloc(1, sizeof(*enc));
    if (enc == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    enc->ctx = avcodec_alloc_context3(codec);
    enc->frame = av_frame_alloc();
    enc->pkt = av_packet_alloc();
    if (enc->ctx == NULL || enc->frame == NULL || enc->pkt == NULL) {
        call_video_enc_destroy(&enc);
        return ERR_OUT_OF_MEMORY;
    }
    enc->width = width;
    enc->height = height;
    enc->ctx->width = (int)width;
    enc->ctx->height = (int)height;
    enc->ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    enc->ctx->time_base = (AVRational){1, (int)CALL_VIDEO_FPS};
    enc->ctx->framerate = (AVRational){(int)CALL_VIDEO_FPS, 1};
    enc->ctx->bit_rate = CALL_VIDEO_BITRATE;
    enc->ctx->gop_size = (int)(CALL_VIDEO_FPS * 2u);
    enc->ctx->max_b_frames = 0;
    enc->ctx->thread_count = 2;
    av_opt_set(enc->ctx->priv_data, "deadline", "realtime", 0);
    av_opt_set_int(enc->ctx->priv_data, "cpu-used", 8, 0);
    av_opt_set_int(enc->ctx->priv_data, "lag-in-frames", 0, 0);
    av_opt_set(enc->ctx->priv_data, "error-resilient", "default", 0);

    if (avcodec_open2(enc->ctx, codec, NULL) < 0) {
        call_video_enc_destroy(&enc);
        return ERR_UNSUPPORTED_FORMAT;
    }
    enc->frame->format = AV_PIX_FMT_YUV420P;
    enc->frame->width = (int)width;
    enc->frame->height = (int)height;
    if (av_frame_get_buffer(enc->frame, 0) < 0) {
        call_video_enc_destroy(&enc);
        return ERR_OUT_OF_MEMORY;
    }
    *out_enc = enc;
    return ERR_OK;
}

void call_video_enc_destroy(CallVideoEnc **enc) {
    if (enc == NULL || *enc == NULL) {
        return;
    }
    CallVideoEnc *e = *enc;
    av_packet_free(&e->pkt);
    av_frame_free(&e->frame);
    avcodec_free_context(&e->ctx);
    free(e);
    *enc = NULL;
}

ErrCode call_video_enc_encode_i420(CallVideoEnc *enc, const uint8_t *y, const uint8_t *u,
                                   const uint8_t *v, int y_stride, int uv_stride,
                                   bool force_keyframe, uint8_t *out_buf, size_t out_cap,
                                   size_t *out_len, bool *out_is_keyframe) {
    if (enc == NULL || y == NULL || u == NULL || v == NULL || out_buf == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_len = 0;
    if (out_is_keyframe != NULL) {
        *out_is_keyframe = false;
    }
    if (av_frame_make_writable(enc->frame) < 0) {
        return ERR_OUT_OF_MEMORY;
    }
    uint32_t w = enc->width;
    uint32_t h = enc->height;
    for (uint32_t row = 0; row < h; row++) {
        memcpy(enc->frame->data[0] + (size_t)row * (size_t)enc->frame->linesize[0],
               y + (size_t)row * (size_t)y_stride, w);
    }
    uint32_t cw = w / 2u;
    uint32_t ch = h / 2u;
    for (uint32_t row = 0; row < ch; row++) {
        memcpy(enc->frame->data[1] + (size_t)row * (size_t)enc->frame->linesize[1],
               u + (size_t)row * (size_t)uv_stride, cw);
        memcpy(enc->frame->data[2] + (size_t)row * (size_t)enc->frame->linesize[2],
               v + (size_t)row * (size_t)uv_stride, cw);
    }
    enc->frame->pts = enc->pts++;
    enc->frame->pict_type = force_keyframe ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;

    if (avcodec_send_frame(enc->ctx, enc->frame) < 0) {
        return ERR_IO;
    }
    int rc = avcodec_receive_packet(enc->ctx, enc->pkt);
    if (rc == AVERROR(EAGAIN)) {
        return ERR_OK;
    }
    if (rc < 0) {
        return ERR_IO;
    }
    size_t sz = (size_t)enc->pkt->size;
    bool is_kf = (enc->pkt->flags & AV_PKT_FLAG_KEY) != 0;
    ErrCode err = ERR_OK;
    if (sz > out_cap) {
        err = ERR_BUFFER_TOO_SMALL;
    } else {
        memcpy(out_buf, enc->pkt->data, sz);
        *out_len = sz;
        if (out_is_keyframe != NULL) {
            *out_is_keyframe = is_kf;
        }
    }
    av_packet_unref(enc->pkt);
    return err;
}

ErrCode call_video_dec_create(CallVideoDec **out_dec) {
    if (out_dec == NULL) {
        return ERR_INVALID_ARG;
    }
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_VP8);
    if (codec == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    CallVideoDec *dec = calloc(1, sizeof(*dec));
    if (dec == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    dec->ctx = avcodec_alloc_context3(codec);
    dec->frame = av_frame_alloc();
    dec->pkt = av_packet_alloc();
    if (dec->ctx == NULL || dec->frame == NULL || dec->pkt == NULL) {
        call_video_dec_destroy(&dec);
        return ERR_OUT_OF_MEMORY;
    }
    dec->ctx->thread_count = 1;
    if (avcodec_open2(dec->ctx, codec, NULL) < 0) {
        call_video_dec_destroy(&dec);
        return ERR_UNSUPPORTED_FORMAT;
    }
    *out_dec = dec;
    return ERR_OK;
}

void call_video_dec_destroy(CallVideoDec **dec) {
    if (dec == NULL || *dec == NULL) {
        return;
    }
    CallVideoDec *d = *dec;
    sws_freeContext(d->sws);
    av_packet_free(&d->pkt);
    av_frame_free(&d->frame);
    avcodec_free_context(&d->ctx);
    free(d);
    *dec = NULL;
}

ErrCode call_video_dec_decode(CallVideoDec *dec, const uint8_t *data, size_t len,
                              uint8_t *out_i420, size_t out_cap, uint32_t *out_w, uint32_t *out_h) {
    if (dec == NULL || data == NULL || len == 0 || len > CALL_VIDEO_MAX_FRAME_BYTES ||
        out_i420 == NULL || out_w == NULL || out_h == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_w = 0;
    *out_h = 0;
    av_packet_unref(dec->pkt);
    if (av_new_packet(dec->pkt, (int)len) < 0) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(dec->pkt->data, data, len);
    int rc = avcodec_send_packet(dec->ctx, dec->pkt);
    av_packet_unref(dec->pkt);
    if (rc < 0) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    rc = avcodec_receive_frame(dec->ctx, dec->frame);
    if (rc < 0) {
        return (rc == AVERROR(EAGAIN)) ? ERR_OK : ERR_UNSUPPORTED_FORMAT;
    }
    int fw = dec->frame->width;
    int fh = dec->frame->height;
    if (fw < 2 || fh < 2 || (uint32_t)fw > CALL_VIDEO_MAX_W || (uint32_t)fh > CALL_VIDEO_MAX_H) {
        av_frame_unref(dec->frame);
        return ERR_TOO_LARGE;
    }
    uint32_t w = (uint32_t)fw & ~1u;
    uint32_t h = (uint32_t)fh & ~1u;
    size_t y_bytes = (size_t)w * (size_t)h;
    size_t uv_bytes = (size_t)(w / 2u) * (size_t)(h / 2u);
    if (out_cap < y_bytes + 2u * uv_bytes) {
        av_frame_unref(dec->frame);
        return ERR_BUFFER_TOO_SMALL;
    }
    dec->sws = sws_getCachedContext(dec->sws, fw, fh, (enum AVPixelFormat)dec->frame->format,
                                    (int)w, (int)h, AV_PIX_FMT_YUV420P, SWS_BILINEAR,
                                    NULL, NULL, NULL);
    if (dec->sws == NULL) {
        av_frame_unref(dec->frame);
        return ERR_OUT_OF_MEMORY;
    }
    uint8_t *dst[4] = {out_i420, out_i420 + y_bytes, out_i420 + y_bytes + uv_bytes, NULL};
    int dst_stride[4] = {(int)w, (int)(w / 2u), (int)(w / 2u), 0};
    int scaled = sws_scale(dec->sws, (const uint8_t *const *)dec->frame->data,
                           dec->frame->linesize, 0, fh, dst, dst_stride);
    av_frame_unref(dec->frame);
    if (scaled <= 0) {
        return ERR_IO;
    }
    *out_w = w;
    *out_h = h;
    return ERR_OK;
}

ErrCode call_video_scale_to_i420(int av_pix_fmt, const uint8_t *const src_planes[4],
                                 const int src_strides[4], int src_w, int src_h,
                                 uint32_t dst_w, uint32_t dst_h, uint8_t *dst_i420) {
    if (src_planes == NULL || src_strides == NULL || dst_i420 == NULL || src_w < 2 || src_h < 2 ||
        dst_w < 2u || dst_h < 2u || dst_w > CALL_VIDEO_MAX_W || dst_h > CALL_VIDEO_MAX_H) {
        return ERR_INVALID_ARG;
    }
    struct SwsContext *sws = sws_getContext(src_w, src_h, (enum AVPixelFormat)av_pix_fmt,
                                            (int)dst_w, (int)dst_h, AV_PIX_FMT_YUV420P,
                                            SWS_BILINEAR, NULL, NULL, NULL);
    if (sws == NULL) {
        return ERR_UNSUPPORTED_FORMAT;
    }
    size_t y_bytes = (size_t)dst_w * (size_t)dst_h;
    size_t uv_bytes = (size_t)(dst_w / 2u) * (size_t)(dst_h / 2u);
    uint8_t *dst[4] = {dst_i420, dst_i420 + y_bytes, dst_i420 + y_bytes + uv_bytes, NULL};
    int dst_stride[4] = {(int)dst_w, (int)(dst_w / 2u), (int)(dst_w / 2u), 0};
    int ok = sws_scale(sws, src_planes, src_strides, 0, src_h, dst, dst_stride);
    sws_freeContext(sws);
    return (ok > 0) ? ERR_OK : ERR_IO;
}

// ===========================================================================
// Fragment reassembler
// ===========================================================================

void call_video_reasm_reset(CallVideoReasm *r) {
    if (r != NULL) {
        memset(r, 0, sizeof(*r));
    }
}

bool call_video_reasm_push(CallVideoReasm *r, uint32_t frame_id, uint16_t frag_idx,
                           uint16_t frag_count, uint16_t width, uint16_t height,
                           bool is_keyframe, const uint8_t *data, size_t len,
                           uint8_t *out_frame, size_t out_cap, size_t *out_len,
                           bool *out_dropped_prev) {
    if (out_dropped_prev != NULL) {
        *out_dropped_prev = false;
    }
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (r == NULL || data == NULL || len == 0 || len > CALL_VIDEO_FRAG_MAX_BYTES ||
        frag_count == 0 || frag_count > CALL_VIDEO_MAX_FRAGS || frag_idx >= frag_count) {
        return false;
    }
    if (r->is_active && (int32_t)(frame_id - r->frame_id) < 0) {
        return false;  // Stale fragment from an older frame.
    }
    if (!r->is_active || frame_id != r->frame_id) {
        if (r->is_active && r->received_count < r->frag_count && out_dropped_prev != NULL) {
            *out_dropped_prev = true;
        }
        memset(r, 0, sizeof(*r));
        r->is_active = true;
        r->frame_id = frame_id;
        r->frag_count = frag_count;
        r->width = width;
        r->height = height;
        r->is_keyframe = is_keyframe;
    } else if (frag_count != r->frag_count) {
        return false;  // Inconsistent fragment count.
    }
    uint64_t bit = 1ULL << frag_idx;
    if ((r->frag_mask & bit) != 0) {
        return false;  // Duplicate fragment.
    }
    r->frag_mask |= bit;
    r->frag_lens[frag_idx] = (uint16_t)len;
    memcpy(r->frags[frag_idx], data, len);
    r->received_count++;
    if (r->received_count < r->frag_count) {
        return false;
    }
    size_t total = 0;
    for (uint16_t i = 0; i < r->frag_count; i++) {
        if (total + r->frag_lens[i] > out_cap) {
            call_video_reasm_reset(r);
            return false;
        }
        memcpy(&out_frame[total], r->frags[i], r->frag_lens[i]);
        total += r->frag_lens[i];
    }
    if (out_len != NULL) {
        *out_len = total;
    }
    r->is_active = false;
    return true;
}
