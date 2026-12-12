#ifndef CLACK_MEDIA_CACHE_H
#define CLACK_MEDIA_CACHE_H

#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

// Local disk cache of attachment blobs: one file per blob in a private
// directory (mode 0700), named by the lowercase hex SHA-256 of its content.
// Remote file names never become paths (CLAUDE.md §1, path traversal).
//
// Files are written to a temporary name and renamed into place, so a
// reader never sees a partial file. A blob from the network is only written
// after its digest matches (media_cache_put).
//
// Blocking file I/O: call from worker threads only, never the UI thread.

#define MEDIA_CACHE_PATH_BYTES 1024u
// Part 18: default client disk cache LRU cap (1 GiB).
#define MEDIA_CACHE_DEFAULT_MAX_MB 1024u
#define MEDIA_CACHE_MAX_CAP_MB     65536u

typedef struct MediaCache MediaCache;

ErrCode media_cache_open(const char *dir, MediaCache **out_cache);
void media_cache_close(MediaCache **cache);

// Part 18: configurable LRU disk cache cap (0 = unlimited).
void media_cache_set_max_bytes(MediaCache *cache, uint64_t max_bytes);
uint64_t media_cache_max_bytes(const MediaCache *cache);
// Evicts least-recently-used blobs until total cached bytes <= max_bytes.
// Optional out-pointers receive remaining bytes and number of evicted files.
ErrCode media_cache_evict(MediaCache *cache, uint64_t *out_bytes_after, uint32_t *out_evicted_count);
// Computes total bytes currently stored in the cache directory.
ErrCode media_cache_total_bytes(const MediaCache *cache, uint64_t *out_bytes);

// "<dir>/<hex digest>".
ErrCode media_cache_path(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                         char out[MEDIA_CACHE_PATH_BYTES]);
// True when the blob is cached with exactly `size` bytes.
bool media_cache_has(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size);

// Hashes `bytes` and writes them only if the digest matches (ERR_INTEGRITY
// otherwise). For data from the network.
ErrCode media_cache_put(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES], ByteSlice bytes);
// Writes bytes whose digest the caller just computed itself (local uploads).
ErrCode media_cache_put_trusted(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                                ByteSlice bytes);

// Reads a cached blob into a new buffer (release with bigbuf_free). ERR_NOT_FOUND if
// absent, ERR_TOO_LARGE above max_bytes.
ErrCode media_cache_read(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                         uint64_t max_bytes, uint8_t **out_bytes, size_t *out_len);
// Copies a cached blob to a destination the user picked in a save dialog.
ErrCode media_cache_export(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                           const char *dest_path);

// Reads a regular file the user chose (upload source) into a new buffer
// (release with bigbuf_free). Refuses directories, devices and anything over max_bytes.
ErrCode media_read_file(const char *path, uint64_t max_bytes, uint8_t **out_bytes, size_t *out_len);

#endif
