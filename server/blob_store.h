#ifndef CLACK_SERVER_BLOB_STORE_H
#define CLACK_SERVER_BLOB_STORE_H

#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

// The hub's attachment storage: one file per blob in a private directory,
// named by the lowercase hex SHA-256 of its contents. Names chosen by users
// never reach the filesystem, so there is no path traversal to defend
// against, and identical files are stored once.
//
// Uploads are written to a temporary file, hashed as they arrive, and only
// renamed into place after the digest and size match. A crash leaves at most
// a "tmp-" file, which is deleted the next time the store is opened.
//
// Used only by the hub thread.

typedef struct BlobStore BlobStore;
typedef struct BlobWriter BlobWriter;

// Creates the directory (mode 0700) if needed and removes stale temp files.
ErrCode blob_store_open(const char *dir, BlobStore **out_store);
void blob_store_close(BlobStore **store);

// ERR_NOT_FOUND if the store does not hold the blob.
ErrCode blob_store_stat(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                        uint64_t *out_size);

// --- Upload ---
ErrCode blob_writer_begin(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                          uint64_t size, BlobWriter **out_writer);
// Part 18 (v16): resumable upload keyed by (owner_id, sha256). If a valid
// partial file already exists on disk (0 < written < size), hashes its prefix
// into the SHA-256 state, sets *out_resume_offset = written, and opens it for
// appending. Full SHA-256 is verified before commit in blob_writer_finish.
ErrCode blob_writer_begin_resumable(BlobStore *store, uint64_t owner_id,
                                    const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                                    uint64_t *out_resume_offset, BlobWriter **out_writer);
// Chunks must arrive in order (offset == bytes written so far) and stay
// within the declared size; anything else is ERR_INTEGRITY.
ErrCode blob_writer_append(BlobWriter *writer, uint64_t offset, ByteSlice data);
uint64_t blob_writer_written(const BlobWriter *writer);
uint64_t blob_writer_size(const BlobWriter *writer);
// Verifies digest and size, then publishes the file. Frees the writer
// either way. ERR_INTEGRITY when the content does not match.
ErrCode blob_writer_finish(BlobWriter **writer);
// Closes and frees a resumable writer while keeping its partial file on disk
// so a reconnecting client can resume from blob_writer_written(). NULL-safe.
void blob_writer_suspend(BlobWriter **writer);
// Deletes the partial file and frees the writer. NULL-safe.
void blob_writer_abort(BlobWriter **writer);

// --- Download ---
// Opens a stored blob for reading. The caller owns *out_fd (close it).
ErrCode blob_store_open_read(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                             int *out_fd, uint64_t *out_size);
// Reads up to len bytes at offset. *out_read == 0 means end of file.
ErrCode blob_store_read_at(int fd, uint64_t offset, uint8_t *buffer, size_t len, size_t *out_read);

// --- Whole blobs (Part 5) ---
// Stores bytes the hub produced itself (avatar renditions); writes their
// digest. Idempotent.
ErrCode blob_store_put(BlobStore *store, ByteSlice data, uint8_t out_sha256[ATTACH_SHA256_BYTES]);
// Deletes a blob's file. A blob that is already gone is not an error.
ErrCode blob_store_remove(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES]);

#endif
