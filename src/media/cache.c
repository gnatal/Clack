#include "media/cache.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "platform/plat_fs.h"

_Static_assert(ATTACH_SHA256_BYTES == CRYPTO_SHA256_BYTES, "digest size mismatch");

#define CACHE_TMP_RANDOM_BYTES 8u
#define CACHE_LRU_TRACK_CAP    1024u

typedef struct {
    char hex[ATTACH_HEX_CHARS + 1];
    uint64_t seq;
} CacheTouchEntry;

struct MediaCache {
    char dir[MEDIA_CACHE_PATH_BYTES];
    uint64_t max_bytes;
    uint64_t next_seq;
    CacheTouchEntry touches[CACHE_LRU_TRACK_CAP];
    size_t touch_count;
};

static bool cache_is_hex_digest_name(const char *name) {
    if (name == NULL || strlen(name) != ATTACH_HEX_CHARS) {
        return false;
    }
    for (size_t i = 0; i < ATTACH_HEX_CHARS; i++) {
        char c = name[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) {
            return false;
        }
    }
    return true;
}

static void cache_record_touch(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (cache == NULL || sha256 == NULL) {
        return;
    }
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(sha256, hex);
    uint64_t seq = ++cache->next_seq;
    for (size_t i = 0; i < cache->touch_count; i++) {
        if (memcmp(cache->touches[i].hex, hex, ATTACH_HEX_CHARS) == 0) {
            cache->touches[i].seq = seq;
            return;
        }
    }
    if (cache->touch_count < CACHE_LRU_TRACK_CAP) {
        memcpy(cache->touches[cache->touch_count].hex, hex, ATTACH_HEX_CHARS + 1u);
        cache->touches[cache->touch_count].seq = seq;
        cache->touch_count++;
        return;
    }
    size_t oldest = 0;
    for (size_t i = 1; i < CACHE_LRU_TRACK_CAP; i++) {
        if (cache->touches[i].seq < cache->touches[oldest].seq) {
            oldest = i;
        }
    }
    memcpy(cache->touches[oldest].hex, hex, ATTACH_HEX_CHARS + 1u);
    cache->touches[oldest].seq = seq;
}

static uint64_t cache_lookup_touch(const MediaCache *cache, const char *hex) {
    for (size_t i = 0; i < cache->touch_count; i++) {
        if (memcmp(cache->touches[i].hex, hex, ATTACH_HEX_CHARS) == 0) {
            return cache->touches[i].seq;
        }
    }
    return 0;
}

// ===========================================================================
// Small file helpers
// ===========================================================================

static ErrCode cache_write_all(int fd, const uint8_t *data, size_t len) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = plat_write(fd, &data[done], len - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return ERR_IO;
        }
        done += (size_t)n;
    }
    return ERR_OK;
}

static ErrCode cache_read_all(int fd, uint8_t *out, size_t len) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = plat_read(fd, &out[done], len - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return ERR_IO;  // Shorter than fstat said: changed underneath us.
        }
        done += (size_t)n;
    }
    return ERR_OK;
}

// Reads an already opened regular file of at most max_bytes.
static ErrCode cache_read_fd(int fd, uint64_t max_bytes, uint8_t **out_bytes, size_t *out_len) {
    PlatStat st = {0};
    if (plat_fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
        return ERR_IO;
    }
    if (st.st_size <= 0) {
        return ERR_NOT_FOUND;
    }
    if ((uint64_t)st.st_size > max_bytes) {
        return ERR_TOO_LARGE;  // Checked before allocating.
    }
    size_t len = (size_t)st.st_size;
    uint8_t *bytes = bigbuf_alloc(len);
    if (bytes == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = cache_read_all(fd, bytes, len);
    if (err != ERR_OK) {
        bigbuf_free(bytes);
        return err;
    }
    *out_bytes = bytes;
    *out_len = len;
    return ERR_OK;
}

// ===========================================================================
// Cache
// ===========================================================================

ErrCode media_cache_open(const char *dir, MediaCache **out_cache) {
    if (dir == NULL || dir[0] == '\0' || out_cache == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t len = strlen(dir);
    if (len + 1u + 5u + ATTACH_HEX_CHARS + 1u + 2u * CACHE_TMP_RANDOM_BYTES + 1u >
        MEDIA_CACHE_PATH_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (plat_mkdir_private(dir) < 0 && errno != EEXIST) {
        LOG_ERROR("could not create the media cache directory (errno %d)", errno);
        return ERR_IO;
    }
    PlatStat st = {0};
    if (plat_stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) {
        return ERR_IO;
    }
    plat_chmod_private_dir(dir);
    MediaCache *cache = calloc(1, sizeof(*cache));
    if (cache == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(cache->dir, dir, len + 1u);
    cache->max_bytes = (uint64_t)MEDIA_CACHE_DEFAULT_MAX_MB * 1024ull * 1024ull;
    *out_cache = cache;
    return ERR_OK;
}

void media_cache_set_max_bytes(MediaCache *cache, uint64_t max_bytes) {
    if (cache != NULL) {
        cache->max_bytes = max_bytes;
    }
}

uint64_t media_cache_max_bytes(const MediaCache *cache) {
    return (cache != NULL) ? cache->max_bytes : 0u;
}

typedef struct {
    char name[ATTACH_HEX_CHARS + 1];
    uint64_t size;
    int64_t mtime;
    uint64_t touch_seq;
} CacheEvictEntry;

static int cache_evict_cmp(const void *a, const void *b) {
    const CacheEvictEntry *ea = a;
    const CacheEvictEntry *eb = b;
    // Untouched files (touch_seq == 0) are older than touched ones; tie-break by mtime then seq.
    if (ea->touch_seq != eb->touch_seq) {
        if (ea->touch_seq == 0) {
            return -1;
        }
        if (eb->touch_seq == 0) {
            return 1;
        }
        return (ea->touch_seq < eb->touch_seq) ? -1 : 1;
    }
    if (ea->mtime != eb->mtime) {
        return (ea->mtime < eb->mtime) ? -1 : 1;
    }
    return strcmp(ea->name, eb->name);
}

ErrCode media_cache_total_bytes(const MediaCache *cache, uint64_t *out_bytes) {
    if (cache == NULL || out_bytes == NULL) {
        return ERR_INVALID_ARG;
    }
    PlatDir *dir = NULL;
    ErrCode err = plat_dir_open(cache->dir, &dir);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t total = 0;
    const char *name = NULL;
    while ((name = plat_dir_next(dir)) != NULL) {
        if (!cache_is_hex_digest_name(name)) {
            continue;
        }
        char path[MEDIA_CACHE_PATH_BYTES];
        int n = snprintf(path, sizeof(path), "%s/%s", cache->dir, name);
        if (n <= 0 || (size_t)n >= sizeof(path)) {
            continue;
        }
        PlatStat st = {0};
        if (plat_lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            total += (uint64_t)st.st_size;
        }
    }
    plat_dir_close(&dir);
    *out_bytes = total;
    return ERR_OK;
}

ErrCode media_cache_evict(MediaCache *cache, uint64_t *out_bytes_after, uint32_t *out_evicted_count) {
    if (cache == NULL) {
        return ERR_INVALID_ARG;
    }
    PlatDir *dir = NULL;
    ErrCode err = plat_dir_open(cache->dir, &dir);
    if (err != ERR_OK) {
        return err;
    }
    CacheEvictEntry *entries = NULL;
    size_t count = 0;
    size_t cap = 0;
    uint64_t total = 0;
    const char *name = NULL;
    while ((name = plat_dir_next(dir)) != NULL) {
        if (!cache_is_hex_digest_name(name)) {
            continue;
        }
        char path[MEDIA_CACHE_PATH_BYTES];
        int n = snprintf(path, sizeof(path), "%s/%s", cache->dir, name);
        if (n <= 0 || (size_t)n >= sizeof(path)) {
            continue;
        }
        PlatStat st = {0};
        if (plat_lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
            continue;
        }
        if (count == cap) {
            size_t next_cap = (cap == 0) ? 64u : cap * 2u;
            CacheEvictEntry *grown = realloc(entries, next_cap * sizeof(*grown));
            if (grown == NULL) {
                free(entries);
                plat_dir_close(&dir);
                return ERR_OUT_OF_MEMORY;
            }
            entries = grown;
            cap = next_cap;
        }
        CacheEvictEntry *e = &entries[count++];
        memcpy(e->name, name, ATTACH_HEX_CHARS + 1u);
        e->size = (uint64_t)st.st_size;
        e->mtime = (int64_t)st.st_mtime;
        e->touch_seq = cache_lookup_touch(cache, name);
        total += e->size;
    }
    plat_dir_close(&dir);

    uint32_t evicted = 0;
    if (cache->max_bytes > 0 && total > cache->max_bytes && count > 0) {
        qsort(entries, count, sizeof(*entries), cache_evict_cmp);
        for (size_t i = 0; i < count && total > cache->max_bytes; i++) {
            char path[MEDIA_CACHE_PATH_BYTES];
            int n = snprintf(path, sizeof(path), "%s/%s", cache->dir, entries[i].name);
            if (n > 0 && (size_t)n < sizeof(path) && plat_unlink(path) == 0) {
                total = (total >= entries[i].size) ? (total - entries[i].size) : 0u;
                evicted++;
            }
        }
    }
    free(entries);
    if (out_bytes_after != NULL) {
        *out_bytes_after = total;
    }
    if (out_evicted_count != NULL) {
        *out_evicted_count = evicted;
    }
    return ERR_OK;
}

void media_cache_close(MediaCache **cache) {
    if (cache == NULL || *cache == NULL) {
        return;
    }
    free(*cache);
    *cache = NULL;
}

ErrCode media_cache_path(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                         char out[MEDIA_CACHE_PATH_BYTES]) {
    if (cache == NULL || sha256 == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(sha256, hex);
    int n = snprintf(out, MEDIA_CACHE_PATH_BYTES, "%s/%s", cache->dir, hex);
    return (n > 0 && (size_t)n < MEDIA_CACHE_PATH_BYTES) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

bool media_cache_has(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size) {
    char path[MEDIA_CACHE_PATH_BYTES];
    if (media_cache_path(cache, sha256, path) != ERR_OK) {
        return false;
    }
    PlatStat st = {0};
    return plat_lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
           (uint64_t)st.st_size == size;
}

ErrCode media_cache_put_trusted(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                                ByteSlice bytes) {
    if (cache == NULL || sha256 == NULL || bytes.ptr == NULL || bytes.len == 0) {
        return ERR_INVALID_ARG;
    }
    char final_path[MEDIA_CACHE_PATH_BYTES];
    char tmp_path[MEDIA_CACHE_PATH_BYTES];
    ErrCode err = media_cache_path(cache, sha256, final_path);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t random[ATTACH_SHA256_BYTES] = {0};
    crypto_random_bytes(random, CACHE_TMP_RANDOM_BYTES);
    char random_hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(random, random_hex);
    random_hex[2u * CACHE_TMP_RANDOM_BYTES] = '\0';
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp-%s", final_path, random_hex);
    if (n <= 0 || (size_t)n >= sizeof(tmp_path)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    int fd = plat_open(tmp_path, O_WRONLY | O_CREAT | O_EXCL | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                       PLAT_MODE_PRIVATE_FILE);
    if (fd < 0) {
        return ERR_IO;
    }
    err = cache_write_all(fd, bytes.ptr, bytes.len);
    if (plat_close(fd) < 0 && err == ERR_OK) {
        err = ERR_IO;
    }
    if (err == ERR_OK && plat_rename(tmp_path, final_path) < 0) {
        err = ERR_IO;
    }
    if (err != ERR_OK) {
        plat_unlink(tmp_path);
    } else {
        cache_record_touch(cache, sha256);
        if (cache->max_bytes > 0) {
            (void)media_cache_evict(cache, NULL, NULL);
        }
    }
    return err;
}

ErrCode media_cache_put(MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES], ByteSlice bytes) {
    if (cache == NULL || sha256 == NULL || bytes.ptr == NULL || bytes.len == 0 ||
        bytes.len > ATTACH_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    uint8_t digest[ATTACH_SHA256_BYTES];
    crypto_sha256(bytes, digest);
    if (!attachment_sha_equal(digest, sha256)) {
        return ERR_INTEGRITY;
    }
    return media_cache_put_trusted(cache, sha256, bytes);
}

ErrCode media_cache_read(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                         uint64_t max_bytes, uint8_t **out_bytes, size_t *out_len) {
    if (out_bytes == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    char path[MEDIA_CACHE_PATH_BYTES];
    ErrCode err = media_cache_path(cache, sha256, path);
    if (err != ERR_OK) {
        return err;
    }
    int fd = plat_open(path, O_RDONLY | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC, 0);
    if (fd < 0) {
        return ERR_NOT_FOUND;
    }
    err = cache_read_fd(fd, max_bytes, out_bytes, out_len);
    plat_close(fd);
    if (err == ERR_OK) {
        // Logical touch for LRU eviction (cast away const for cache metadata only).
        cache_record_touch((MediaCache *)(uintptr_t)cache, sha256);
    }
    return err;
}

ErrCode media_cache_export(const MediaCache *cache, const uint8_t sha256[ATTACH_SHA256_BYTES],
                           const char *dest_path) {
    if (dest_path == NULL || dest_path[0] == '\0') {
        return ERR_INVALID_ARG;
    }
    uint8_t *bytes = NULL;
    size_t len = 0;
    ErrCode err = media_cache_read(cache, sha256, ATTACH_MAX_BYTES, &bytes, &len);
    if (err != ERR_OK) {
        return err;
    }
    // The user chose this path in a save dialog (which asks before replacing
    // a file). Never follow a symlink planted at that name.
    int fd = plat_open(dest_path, O_WRONLY | O_CREAT | O_TRUNC | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                       PLAT_MODE_PUBLIC_FILE);
    if (fd < 0) {
        bigbuf_free(bytes);
        return ERR_IO;
    }
    err = cache_write_all(fd, bytes, len);
    if (plat_close(fd) < 0 && err == ERR_OK) {
        err = ERR_IO;
    }
    bigbuf_free(bytes);
    return err;
}

ErrCode media_read_file(const char *path, uint64_t max_bytes, uint8_t **out_bytes, size_t *out_len) {
    if (path == NULL || path[0] == '\0' || out_bytes == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    // O_NONBLOCK: opening a FIFO the user picked must not hang the worker.
    int fd = plat_open(path, O_RDONLY | PLAT_O_CLOEXEC | PLAT_O_NONBLOCK, 0);
    if (fd < 0) {
        return ERR_NOT_FOUND;
    }
    ErrCode err = cache_read_fd(fd, max_bytes, out_bytes, out_len);
    plat_close(fd);
    return err;
}
