#ifndef CLACK_SERVER_BLOB_STORE_H
#define CLACK_SERVER_BLOB_STORE_H

#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

typedef struct BlobStore BlobStore;
typedef struct BlobWriter BlobWriter;

ErrCode blob_store_open(const char *dir, BlobStore **out_store);
void blob_store_close(BlobStore **store);

ErrCode blob_store_stat(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                        uint64_t *out_size);

ErrCode blob_writer_begin(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                          uint64_t size, BlobWriter **out_writer);
ErrCode blob_writer_begin_resumable(BlobStore *store, uint64_t owner_id,
                                    const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                                    uint64_t *out_resume_offset, BlobWriter **out_writer);
ErrCode blob_writer_append(BlobWriter *writer, uint64_t offset, ByteSlice data);
uint64_t blob_writer_written(const BlobWriter *writer);
uint64_t blob_writer_size(const BlobWriter *writer);
ErrCode blob_writer_finish(BlobWriter **writer);
void blob_writer_suspend(BlobWriter **writer);
void blob_writer_abort(BlobWriter **writer);

ErrCode blob_store_open_read(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES],
                             int *out_fd, uint64_t *out_size);
ErrCode blob_store_read_at(int fd, uint64_t offset, uint8_t *buffer, size_t len, size_t *out_read);

ErrCode blob_store_put(BlobStore *store, ByteSlice data, uint8_t out_sha256[ATTACH_SHA256_BYTES]);
ErrCode blob_store_remove(BlobStore *store, const uint8_t sha256[ATTACH_SHA256_BYTES]);

#endif
