#ifndef CLACK_MEDIA_FF_SOURCE_H
#define CLACK_MEDIA_FF_SOURCE_H

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

#include "core/err.h"
#include "core/str.h"

#define FF_MAX_SOURCE_PIXELS (40u * 1000u * 1000u)
#define FF_MAX_SOURCE_SIDE   16384

typedef struct FfSource FfSource;

void ff_init_logging(void);

ErrCode ff_source_open(ByteSlice data, FfSource **out_source);
void ff_source_close(FfSource **source);
AVFormatContext *ff_source_format(FfSource *source);

int ff_find_video_stream(AVFormatContext *fmt);
int ff_find_audio_stream(AVFormatContext *fmt);

bool ff_dimensions_ok(int width, int height);
ErrCode ff_open_decoder(const AVStream *stream, int threads, AVCodecContext **out_ctx);

uint32_t ff_duration_ms(const AVFormatContext *fmt);

#endif
