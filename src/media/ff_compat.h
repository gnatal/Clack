#ifndef CLACK_MEDIA_FF_COMPAT_H
#define CLACK_MEDIA_FF_COMPAT_H

#include <stdint.h>

#include <libavformat/avformat.h>
#include <libswresample/swresample.h>

#if LIBSWRESAMPLE_VERSION_MAJOR >= 5
typedef uint8_t *const *FfSwrOutPlanes;
typedef const uint8_t *const *FfSwrInPlanes;
#else
typedef uint8_t **FfSwrOutPlanes;
typedef const uint8_t **FfSwrInPlanes;
#endif

#if LIBAVFORMAT_VERSION_MAJOR >= 61
typedef const uint8_t *FfAvioWriteBuf;
#else
typedef uint8_t *FfAvioWriteBuf;
#endif

#endif
