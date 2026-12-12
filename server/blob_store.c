#include "blob_store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "platform/plat_fs.h"

#define BLOB_PATH_BYTES 1024u
#define BLOB_TMP_PREFIX "tmp-"
#define BLOB_PART_PREFIX "part-"
#define BLOB_TMP_RANDOM_BYTES 8u
#define BLOB_RESUME_HASH_BUF 32768u

_Static_assert(ATTACH_SHA256_BYTES == CRYPTO_SHA256_BYTES, "digest size mismatch");

struct BlobStore {
    char dir[BLOB_PATH_BYTES];
};

struct BlobWriter {
    int fd;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
    uint64_t written;
    CryptoSha256 *hash;
    char tmp_path[BLOB_PATH_BYTES];
    char final_path[BLOB_PATH_BYTES];
};

// ===========================================================================
// Paths
// ===========================================================================

static ErrCode blob_path(const BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                         char out[BLOB_PATH_BYTES]) {
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(sha256, hex);
    int n = snprintf(out, BLOB_PATH_BYTES, "%s/%s", store->dir, hex);
    return (n > 0 && (size_t)n < BLOB_PATH_BYTES) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

// A unique temp name: the digest alone is not enough when two users upload
// the same file at the same time.
static ErrCode blob_tmp_path(const BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                             char out[BLOB_PATH_BYTES]) {
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(sha256, hex);
    uint8_t random[ATTACH_SHA256_BYTES] = {0};
    crypto_random_bytes(random, BLOB_TMP_RANDOM_BYTES);
    char random_hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(random, random_hex);
    random_hex[BLOB_TMP_RANDOM_BYTES * 2u] = '\0';
    int n = snprintf(out, BLOB_PATH_BYTES, "%s/" BLOB_TMP_PREFIX "%s-%s", store->dir, hex, random_hex);
    return (n > 0 && (size_t)n < BLOB_PATH_BYTES) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

// Per-(owner, digest) partial file for resumable uploads (Part 18).
static ErrCode blob_part_path(const BlobStore *store, uint64_t owner_id,
                              const uint8_t sha256[ATTACH_SHA256_BYTES],
                              char out[BLOB_PATH_BYTES]) {
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(sha256, hex);
    int n = snprintf(out, BLOB_PATH_BYTES, "%s/" BLOB_PART_PREFIX "%llu-%s", store->dir,
                     (unsigned long long)owner_id, hex);
    return (n > 0 && (size_t)n < BLOB_PATH_BYTES) ? ERR_OK : ERR_BUFFER_TOO_SMALL;
}

// ===========================================================================
// Store
// ===========================================================================

// Deletes leftovers from uploads interrupted by a crash.
static void blob_store_sweep_tmp(const BlobStore *store) {
    PlatDir *dir = NULL;
    if (plat_dir_open(store->dir, &dir) != ERR_OK) {
        return;
    }
    const char *name = NULL;
    while ((name = plat_dir_next(dir)) != NULL) {
        if (strncmp(name, BLOB_TMP_PREFIX, sizeof(BLOB_TMP_PREFIX) - 1u) != 0) {
            continue;
        }
        char path[BLOB_PATH_BYTES];
        int n = snprintf(path, sizeof(path), "%s/%s", store->dir, name);
        if (n > 0 && (size_t)n < sizeof(path)) {
            plat_unlink(path);
        }
    }
    plat_dir_close(&dir);
}

ErrCode blob_store_open(const char *dir, BlobStore **out_store) {
    if (dir == NULL || dir[0] == '\0' || out_store == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t len = strlen(dir);
    // Room for "/<64 hex>" or "/tmp-<hex>-<random>" after the directory.
    if (len + 1u + 4u + ATTACH_HEX_CHARS + 1u + BLOB_TMP_RANDOM_BYTES * 2u + 1u > BLOB_PATH_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (plat_mkdir_private(dir) < 0 && errno != EEXIST) {
        LOG_ERROR("could not create blob directory (errno %d)", errno);
        return ERR_IO;
    }
    PlatStat st = {0};
    if (plat_stat(dir, &st) < 0 || !S_ISDIR(st.st_mode)) {
        return ERR_IO;
    }
    plat_chmod_private_dir(dir);  // Attachments are private to the hub's account.
    BlobStore *store = calloc(1, sizeof(*store));
    if (store == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(store->dir, dir, len + 1u);
    blob_store_sweep_tmp(store);
    *out_store = store;
    return ERR_OK;
}

void blob_store_close(BlobStore **store) {
    if (store == NULL || *store == NULL) {
        return;
    }
    free(*store);
    *store = NULL;
}

ErrCode blob_store_stat(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                        uint64_t *out_size) {
    if (store == NULL || sha256 == NULL || out_size == NULL) {
        return ERR_INVALID_ARG;
    }
    char path[BLOB_PATH_BYTES];
    ErrCode err = blob_path(store, sha256, path);
    if (err != ERR_OK) {
        return err;
    }
    PlatStat st = {0};
    if (plat_lstat(path, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        return ERR_NOT_FOUND;
    }
    *out_size = (uint64_t)st.st_size;
    return ERR_OK;
}

// ===========================================================================
// Writer
// ===========================================================================

ErrCode blob_writer_begin(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                          uint64_t size, BlobWriter **out_writer) {
    if (store == NULL || sha256 == NULL || out_writer == NULL || size == 0 || size > ATTACH_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    BlobWriter *w = calloc(1, sizeof(*w));
    if (w == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->fd = -1;
    memcpy(w->sha256, sha256, ATTACH_SHA256_BYTES);
    w->size = size;
    ErrCode err = blob_path(store, sha256, w->final_path);
    if (err == ERR_OK) {
        err = blob_tmp_path(store, sha256, w->tmp_path);
    }
    if (err == ERR_OK) {
        err = crypto_sha256_create(&w->hash);
    }
    if (err == ERR_OK) {
        w->fd = plat_open(w->tmp_path, O_WRONLY | O_CREAT | O_EXCL | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                          PLAT_MODE_PRIVATE_FILE);
        err = (w->fd >= 0) ? ERR_OK : ERR_IO;
    }
    if (err != ERR_OK) {
        blob_writer_abort(&w);
        return err;
    }
    *out_writer = w;
    return ERR_OK;
}

static ErrCode blob_hash_existing_prefix(int fd, uint64_t len, CryptoSha256 *hash) {
    uint8_t buf[BLOB_RESUME_HASH_BUF];
    uint64_t done = 0;
    while (done < len) {
        size_t want = (len - done < sizeof(buf)) ? (size_t)(len - done) : sizeof(buf);
        ssize_t n = plat_pread(fd, buf, want, done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return ERR_IO;
        }
        crypto_sha256_update(hash, bytes_make(buf, (size_t)n));
        done += (uint64_t)n;
    }
    return ERR_OK;
}

ErrCode blob_writer_begin_resumable(BlobStore *store, uint64_t owner_id,
                                    const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                                    uint64_t *out_resume_offset, BlobWriter **out_writer) {
    if (store == NULL || owner_id == 0 || sha256 == NULL || out_resume_offset == NULL ||
        out_writer == NULL || size == 0 || size > ATTACH_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    BlobWriter *w = calloc(1, sizeof(*w));
    if (w == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->fd = -1;
    memcpy(w->sha256, sha256, ATTACH_SHA256_BYTES);
    w->size = size;
    ErrCode err = blob_path(store, sha256, w->final_path);
    if (err == ERR_OK) {
        err = blob_part_path(store, owner_id, sha256, w->tmp_path);
    }
    if (err == ERR_OK) {
        err = crypto_sha256_create(&w->hash);
    }
    if (err == ERR_OK) {
        w->fd = plat_open(w->tmp_path, O_RDWR | O_CREAT | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                          PLAT_MODE_PRIVATE_FILE);
        err = (w->fd >= 0) ? ERR_OK : ERR_IO;
    }
    uint64_t resume_offset = 0;
    if (err == ERR_OK) {
        PlatStat st = {0};
        if (plat_fstat(w->fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
            (uint64_t)st.st_size < size) {
            uint64_t existing = (uint64_t)st.st_size;
            if (blob_hash_existing_prefix(w->fd, existing, w->hash) == ERR_OK &&
                plat_lseek(w->fd, (int64_t)existing, SEEK_SET) == (int64_t)existing) {
                resume_offset = existing;
                w->written = existing;
            } else {
                // Unreadable partial file: restart cleanly from 0.
                crypto_sha256_destroy(&w->hash);
                err = crypto_sha256_create(&w->hash);
                if (err == ERR_OK && (plat_ftruncate(w->fd, 0) < 0 || plat_lseek(w->fd, 0, SEEK_SET) != 0)) {
                    err = ERR_IO;
                }
            }
        } else if (st.st_size > 0) {
            if (plat_ftruncate(w->fd, 0) < 0 || plat_lseek(w->fd, 0, SEEK_SET) != 0) {
                err = ERR_IO;
            }
        }
    }
    if (err != ERR_OK) {
        blob_writer_abort(&w);
        return err;
    }
    *out_resume_offset = resume_offset;
    *out_writer = w;
    return ERR_OK;
}

static ErrCode blob_write_all(int fd, const uint8_t *data, size_t len) {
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

ErrCode blob_writer_append(BlobWriter *writer, uint64_t offset, ByteSlice data) {
    if (writer == NULL || data.ptr == NULL || data.len == 0) {
        return ERR_INVALID_ARG;
    }
    if (offset != writer->written || data.len > writer->size - writer->written) {
        return ERR_INTEGRITY;
    }
    ErrCode err = blob_write_all(writer->fd, data.ptr, data.len);
    if (err != ERR_OK) {
        return err;
    }
    crypto_sha256_update(writer->hash, data);
    writer->written += data.len;
    return ERR_OK;
}

uint64_t blob_writer_written(const BlobWriter *writer) {
    return writer->written;
}

uint64_t blob_writer_size(const BlobWriter *writer) {
    return writer->size;
}

ErrCode blob_writer_finish(BlobWriter **writer) {
    if (writer == NULL || *writer == NULL) {
        return ERR_INVALID_ARG;
    }
    BlobWriter *w = *writer;
    uint8_t digest[ATTACH_SHA256_BYTES];
    crypto_sha256_final(w->hash, digest);
    ErrCode err = ERR_OK;
    if (w->written != w->size || !attachment_sha_equal(digest, w->sha256)) {
        err = ERR_INTEGRITY;
    }
    // Durable before visible: a crash must never publish a torn file.
    if (err == ERR_OK && plat_fsync(w->fd) < 0) {
        err = ERR_IO;
    }
    if (err == ERR_OK && plat_rename(w->tmp_path, w->final_path) < 0) {
        err = ERR_IO;
    }
    if (err == ERR_OK) {
        w->tmp_path[0] = '\0';  // Published: nothing to delete.
    }
    blob_writer_abort(writer);
    return err;
}

void blob_writer_suspend(BlobWriter **writer) {
    if (writer == NULL || *writer == NULL) {
        return;
    }
    BlobWriter *w = *writer;
    if (w->fd >= 0) {
        plat_close(w->fd);
        w->fd = -1;
    }
    crypto_sha256_destroy(&w->hash);
    free(w);
    *writer = NULL;
}

void blob_writer_abort(BlobWriter **writer) {
    if (writer == NULL || *writer == NULL) {
        return;
    }
    BlobWriter *w = *writer;
    if (w->fd >= 0) {
        plat_close(w->fd);
        w->fd = -1;
    }
    if (w->tmp_path[0] != '\0') {
        plat_unlink(w->tmp_path);
    }
    crypto_sha256_destroy(&w->hash);
    free(w);
    *writer = NULL;
}

// ===========================================================================
// Reader
// ===========================================================================

ErrCode blob_store_open_read(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                             int *out_fd, uint64_t *out_size) {
    if (store == NULL || sha256 == NULL || out_fd == NULL || out_size == NULL) {
        return ERR_INVALID_ARG;
    }
    char path[BLOB_PATH_BYTES];
    ErrCode err = blob_path(store, sha256, path);
    if (err != ERR_OK) {
        return err;
    }
    int fd = plat_open(path, O_RDONLY | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC, 0);
    if (fd < 0) {
        return ERR_NOT_FOUND;
    }
    PlatStat st = {0};
    bool is_ok = plat_fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
                 (uint64_t)st.st_size <= ATTACH_MAX_BYTES;
    if (!is_ok) {
        plat_close(fd);
        return ERR_NOT_FOUND;
    }
    *out_fd = fd;
    *out_size = (uint64_t)st.st_size;
    return ERR_OK;
}

ErrCode blob_store_read_at(int fd, uint64_t offset, uint8_t *buffer, size_t len, size_t *out_read) {
    if (fd < 0 || buffer == NULL || out_read == NULL || offset > (uint64_t)INT64_MAX) {
        return ERR_INVALID_ARG;
    }
    for (;;) {
        ssize_t n = plat_pread(fd, buffer, len, offset);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            return ERR_IO;
        }
        *out_read = (size_t)n;
        return ERR_OK;
    }
}

// ===========================================================================
// Whole blobs (Part 5: avatars made by the hub itself)
// ===========================================================================

ErrCode blob_store_put(BlobStore *store, ByteSlice data, uint8_t out_sha256[ATTACH_SHA256_BYTES]) {
    if (store == NULL || data.ptr == NULL || data.len == 0 || out_sha256 == NULL) {
        return ERR_INVALID_ARG;
    }
    crypto_sha256(data, out_sha256);
    uint64_t existing = 0;
    if (blob_store_stat(store, out_sha256, &existing) == ERR_OK) {
        return ERR_OK;  // Content-addressed: same digest, same bytes.
    }
    BlobWriter *writer = NULL;
    ErrCode err = blob_writer_begin(store, out_sha256, data.len, &writer);
    if (err == ERR_OK) {
        err = blob_writer_append(writer, 0, data);
    }
    if (err != ERR_OK) {
        blob_writer_abort(&writer);
        return err;
    }
    return blob_writer_finish(&writer);
}

ErrCode blob_store_remove(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (store == NULL || sha256 == NULL) {
        return ERR_INVALID_ARG;
    }
    char path[BLOB_PATH_BYTES];
    ErrCode err = blob_path(store, sha256, path);
    if (err != ERR_OK) {
        return err;
    }
    if (plat_unlink(path) < 0 && errno != ENOENT) {
        return ERR_IO;
    }
    return ERR_OK;
}
