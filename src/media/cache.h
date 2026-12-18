#ifndef CLACK_MEDIA_CACHE_H
#define CLACK_MEDIA_CACHE_H

#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

#define MEDIA_CACHE_PATH_BYTES 1024u
#define MEDIA_CACHE_DEFAULT_MAX_MB 1024u
#define MEDIA_CACHE_MAX_CAP_MB     65536u

typedef struct MediaCache MediaCache;

ErrCode media_cache_open(const char *dir, MediaCache **out_cache);
void media_cache_close(MediaCache **cache);

void media_cache_set_max_bytes(MediaCache *cache, uint64_t max_bytes);
uint64_t media_cache_max_bytes(const MediaCache *cache);
ErrCode media_cache_evict(MediaCache *cache, uint64_t *out_bytes_after, uint32_t *out_evicted_count);
ErrCode media_cache_total_bytes(const MediaCache *cache, uint64_t *out_bytes);

ErrCode media_cache_path(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                         char out[MEDIA_CACHE_PATH_BYTES]);
bool media_cache_has(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size);

ErrCode media_cache_put(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES], ByteSlice bytes);
ErrCode media_cache_put_trusted(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                                ByteSlice bytes);

ErrCode media_cache_read(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                         uint64_t max_bytes, uint8_t **out_bytes, size_t *out_len);
ErrCode media_cache_export(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                           const char *dest_path);

ErrCode media_read_file(const char *path, uint64_t max_bytes, uint8_t **out_bytes, size_t *out_len);

#endif
