#ifndef CLACK_MEDIA_FF_SOURCE_H
#define CLACK_MEDIA_FF_SOURCE_H

// Internal to media/: the one place FFmpeg is pointed at untrusted bytes.
// Shared by decode.c (thumbnails, probing) and player.c (playback).
//
// Hardening (media parsers are a classic attack surface):
//   * Input comes from memory through a custom reader: FFmpeg never opens a
//     path or URL, and every nested open (HLS segments, concat lists, MOV
//     external references...) is refused by a deny-all io_open callback.
//   * Only whitelisted demuxers and decoders may run.
//   * Dimensions are checked before any decoder opens, and FFmpeg's own
//     max_pixels guard is set as a second line of defence.

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

#include "core/err.h"
#include "core/str.h"

// Largest picture we agree to decode (about a 40-megapixel photo) and the
// longest side. A decompression bomb is refused before allocation.
#define FF_MAX_SOURCE_PIXELS (40u * 1000u * 1000u)
#define FF_MAX_SOURCE_SIDE   16384

typedef struct FfSource FfSource;

void ff_init_logging(void);

// `data` must stay valid (and unchanged) until ff_source_close.
ErrCode ff_source_open(ByteSlice data, FfSource **out_source);
void ff_source_close(FfSource **source);
AVFormatContext *ff_source_format(FfSource *source);

// Best non-cover-art video stream, or -1.
int ff_find_video_stream(AVFormatContext *fmt);
int ff_find_audio_stream(AVFormatContext *fmt);

bool ff_dimensions_ok(int width, int height);
// Opens a whitelisted decoder for one stream. threads: 1 for thumbnails.
ErrCode ff_open_decoder(const AVStream *stream, int threads, AVCodecContext **out_ctx);

// Container duration in ms (0 when unknown), clamped to a sane range.
uint32_t ff_duration_ms(const AVFormatContext *fmt);

#endif
