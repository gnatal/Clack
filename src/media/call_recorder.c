#include "media/call_recorder.h"

#include <stdlib.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>

#include "media/call_video.h"

struct CallRecorder {
    AVFormatContext *fmt;
    AVStream *audio_stream;
    AVStream *video_stream;
    uint32_t sample_rate;
    uint32_t video_w;
    uint32_t video_h;
    int64_t audio_samples_written;
    bool header_written;
};

ErrCode call_recorder_open(const char *path, uint32_t sample_rate, uint32_t video_w,
                           uint32_t video_h, CallRecorder **out_rec) {
    if (path == NULL || path[0] == '\0' || sample_rate < 8000u || sample_rate > 96000u ||
        out_rec == NULL) {
        return ERR_INVALID_ARG;
    }
    if ((video_w != 0 || video_h != 0) &&
        (video_w < 16u || video_h < 16u || video_w > CALL_VIDEO_MAX_W ||
         video_h > CALL_VIDEO_MAX_H || (video_w & 1u) != 0 || (video_h & 1u) != 0)) {
        return ERR_INVALID_ARG;
    }

    CallRecorder *rec = calloc(1u, sizeof(*rec));
    if (rec == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    rec->sample_rate = sample_rate;
    rec->video_w = video_w;
    rec->video_h = video_h;

    if (avformat_alloc_output_context2(&rec->fmt, NULL, "matroska", path) < 0 ||
        rec->fmt == NULL) {
        call_recorder_close(&rec);
        return ERR_IO;
    }

    rec->audio_stream = avformat_new_stream(rec->fmt, NULL);
    if (rec->audio_stream == NULL) {
        call_recorder_close(&rec);
        return ERR_OUT_OF_MEMORY;
    }
    rec->audio_stream->time_base = (AVRational){1, (int)sample_rate};
    rec->audio_stream->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
    rec->audio_stream->codecpar->codec_id = AV_CODEC_ID_PCM_S16LE;
    rec->audio_stream->codecpar->sample_rate = (int)sample_rate;
    rec->audio_stream->codecpar->bits_per_coded_sample = 16;
    rec->audio_stream->codecpar->bit_rate = (int64_t)sample_rate * 16;
    av_channel_layout_default(&rec->audio_stream->codecpar->ch_layout, 1);

    if (video_w > 0 && video_h > 0) {
        rec->video_stream = avformat_new_stream(rec->fmt, NULL);
        if (rec->video_stream == NULL) {
            call_recorder_close(&rec);
            return ERR_OUT_OF_MEMORY;
        }
        rec->video_stream->time_base = (AVRational){1, 1000};
        rec->video_stream->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
        rec->video_stream->codecpar->codec_id = AV_CODEC_ID_RAWVIDEO;
        rec->video_stream->codecpar->format = AV_PIX_FMT_YUV420P;
        rec->video_stream->codecpar->width = (int)video_w;
        rec->video_stream->codecpar->height = (int)video_h;
    }

    if (avio_open(&rec->fmt->pb, path, AVIO_FLAG_WRITE) < 0) {
        call_recorder_close(&rec);
        return ERR_IO;
    }
    if (avformat_write_header(rec->fmt, NULL) < 0) {
        call_recorder_close(&rec);
        return ERR_IO;
    }
    rec->header_written = true;
    *out_rec = rec;
    return ERR_OK;
}

ErrCode call_recorder_write_audio(CallRecorder *rec, const int16_t *pcm, size_t sample_count) {
    if (rec == NULL || pcm == NULL || sample_count == 0 || sample_count > 48000u) {
        return ERR_INVALID_ARG;
    }
    size_t byte_len = sample_count * sizeof(int16_t);
    AVPacket *pkt = av_packet_alloc();
    if (pkt == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (av_new_packet(pkt, (int)byte_len) < 0) {
        av_packet_free(&pkt);
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(pkt->data, pcm, byte_len);
    pkt->stream_index = rec->audio_stream->index;
    pkt->pts = av_rescale_q(rec->audio_samples_written, (AVRational){1, (int)rec->sample_rate},
                            rec->audio_stream->time_base);
    pkt->dts = pkt->pts;
    pkt->duration = av_rescale_q((int64_t)sample_count, (AVRational){1, (int)rec->sample_rate},
                                 rec->audio_stream->time_base);
    rec->audio_samples_written += (int64_t)sample_count;

    int rc = av_interleaved_write_frame(rec->fmt, pkt);
    av_packet_free(&pkt);
    return (rc < 0) ? ERR_IO : ERR_OK;
}

ErrCode call_recorder_write_video_i420(CallRecorder *rec, const uint8_t *i420, uint32_t w,
                                       uint32_t h, int64_t pts_ms) {
    if (rec == NULL || rec->video_stream == NULL || i420 == NULL ||
        w != rec->video_w || h != rec->video_h || pts_ms < 0) {
        return ERR_INVALID_ARG;
    }
    size_t frame_bytes = (size_t)w * (size_t)h * 3u / 2u;
    AVPacket *pkt = av_packet_alloc();
    if (pkt == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (av_new_packet(pkt, (int)frame_bytes) < 0) {
        av_packet_free(&pkt);
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(pkt->data, i420, frame_bytes);
    pkt->stream_index = rec->video_stream->index;
    pkt->pts = av_rescale_q(pts_ms, (AVRational){1, 1000}, rec->video_stream->time_base);
    pkt->dts = pkt->pts;
    pkt->flags |= AV_PKT_FLAG_KEY;
    int rc = av_interleaved_write_frame(rec->fmt, pkt);
    av_packet_free(&pkt);
    return (rc < 0) ? ERR_IO : ERR_OK;
}

uint64_t call_recorder_duration_ms(const CallRecorder *rec) {
    if (rec == NULL || rec->sample_rate == 0) {
        return 0;
    }
    return (uint64_t)rec->audio_samples_written * 1000u / (uint64_t)rec->sample_rate;
}

void call_recorder_close(CallRecorder **rec_ptr) {
    if (rec_ptr == NULL || *rec_ptr == NULL) {
        return;
    }
    CallRecorder *rec = *rec_ptr;
    if (rec->fmt != NULL) {
        if (rec->header_written) {
            av_write_trailer(rec->fmt);
        }
        if (rec->fmt->pb != NULL) {
            avio_closep(&rec->fmt->pb);
        }
        avformat_free_context(rec->fmt);
    }
    free(rec);
    *rec_ptr = NULL;
}
