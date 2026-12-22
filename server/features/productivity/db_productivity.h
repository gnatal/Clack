#ifndef CLACK_SERVER_FEATURES_PRODUCTIVITY_DB_PRODUCTIVITY_H
#define CLACK_SERVER_FEATURES_PRODUCTIVITY_DB_PRODUCTIVITY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_count_pins(ServerDb *db, uint64_t channel_id, uint32_t *out_count);
ErrCode sdb_add_pin(ServerDb *db, const SdbPin *pin, bool *out_added);
ErrCode sdb_remove_pin(ServerDb *db, uint64_t channel_id, uint64_t message_id, bool *out_removed);
ErrCode sdb_list_pins(ServerDb *db, uint64_t channel_id, uint64_t after_message_id, SdbPin *out,
                      uint32_t cap, uint32_t *out_count);
ErrCode sdb_set_read_cursor(ServerDb *db, const SdbReadCursor *cursor);
ErrCode sdb_list_read_cursors(ServerDb *db, uint64_t channel_id, uint64_t viewer_id, uint64_t after_user_id,
                              SdbReadCursor *out, uint32_t cap, uint32_t *out_count);
ErrCode sdb_delete_member_cursor(ServerDb *db, uint64_t channel_id, uint64_t user_id);
ErrCode sdb_count_user_scheduled(ServerDb *db, uint64_t user_id, uint32_t *out_count);
ErrCode sdb_insert_scheduled(ServerDb *db, const SdbScheduledMeta *meta, ByteSlice ciphertext,
                             uint64_t *out_id);
ErrCode sdb_delete_scheduled_own(ServerDb *db, uint64_t scheduled_id, uint64_t user_id, bool *out_deleted);
ErrCode sdb_delete_scheduled_by_id(ServerDb *db, uint64_t scheduled_id);
ErrCode sdb_list_user_scheduled(ServerDb *db, uint64_t user_id, SdbScheduledMeta *out, uint32_t cap,
                                uint32_t *out_count);
ErrCode sdb_next_scheduled_due_ms(ServerDb *db, int64_t *out_due_ms);
ErrCode sdb_next_due_scheduled(ServerDb *db, int64_t now_ms, SdbScheduledMeta *out_meta, uint8_t *out_ct,
                               size_t ct_cap, bool *out_found);
ErrCode sdb_get_user_bookmarks(ServerDb *db, uint64_t user_id, uint64_t *out_version,
                               int64_t *out_updated_at_ms, uint8_t *out_blob, size_t blob_cap,
                               size_t *out_len, bool *out_found);
ErrCode sdb_set_user_bookmarks(ServerDb *db, uint64_t user_id, uint64_t version, int64_t updated_at_ms,
                               ByteSlice blob);

#endif
