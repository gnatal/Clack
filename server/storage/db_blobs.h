#ifndef CLACK_SERVER_STORAGE_DB_BLOBS_H
#define CLACK_SERVER_STORAGE_DB_BLOBS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_record_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                        uint64_t owner_id, int64_t now_ms);
ErrCode sdb_blob_owned(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                       bool *out_owned, uint64_t *out_size);
ErrCode sdb_blob_visible(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                         bool *out_visible);
ErrCode sdb_blob_is_referenced(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], bool *out_referenced);
ErrCode sdb_delete_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES]);
ErrCode sdb_record_channel_blob(ServerDb *db, uint64_t channel_id,
                                const uint8_t sha256[ATTACH_SHA256_BYTES]);
ErrCode sdb_load_user_blob_bytes(ServerDb *db, SdbUserBytesVisitor visit, void *userdata);
ErrCode sdb_blob_totals(ServerDb *db, uint64_t *out_files, uint64_t *out_bytes);
ErrCode sdb_channel_blob_shas(ServerDb *db, uint64_t channel_id, SdbBlobRef *out, size_t cap, size_t *out_count);
ErrCode sdb_delete_channel_blob(ServerDb *db, uint64_t channel_id, const uint8_t sha256[ATTACH_SHA256_BYTES]);
ErrCode sdb_orphan_blobs(ServerDb *db, int64_t created_before_ms, SdbBlobRef *out, size_t cap, size_t *out_count);
ErrCode sdb_blob_owner_ids(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t *out, size_t cap,
                           size_t *out_count);

#endif
