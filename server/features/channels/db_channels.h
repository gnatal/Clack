#ifndef CLACK_SERVER_FEATURES_CHANNELS_DB_CHANNELS_H
#define CLACK_SERVER_FEATURES_CHANNELS_DB_CHANNELS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_load_channels(ServerDb *db, SdbChannelVisitor visit, void *userdata);
ErrCode sdb_load_members(ServerDb *db, SdbMemberVisitor visit, void *userdata);
ErrCode sdb_insert_channel(ServerDb *db, StrSlice name, uint64_t creator_id, uint8_t visibility, int64_t now_ms,
                           uint64_t *out_id);
ErrCode sdb_insert_member(ServerDb *db, uint64_t channel_id, uint64_t user_id, int64_t now_ms);
ErrCode sdb_insert_dm_channel(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, int64_t now_ms,
                              uint64_t *out_id);
ErrCode sdb_remove_member(ServerDb *db, uint64_t channel_id, uint64_t user_id);
ErrCode sdb_put_sender_key(ServerDb *db, uint64_t channel_id, uint64_t sender_id, uint64_t recipient_id,
                           uint32_t epoch, ByteSlice ciphertext, int64_t now_ms, uint32_t keep_epochs);
ErrCode sdb_next_sender_key(ServerDb *db, uint64_t recipient_id, uint64_t after_row_id, bool *out_found,
                            SdbSenderKey *out_key);
ErrCode sdb_insert_group_dm(ServerDb *db, StrSlice key_name, uint64_t creator_id, int64_t now_ms,
                            const uint64_t *member_ids, size_t count, uint64_t *out_id);
ErrCode sdb_set_channel_name(ServerDb *db, uint64_t channel_id, StrSlice name);
ErrCode sdb_set_channel_topic(ServerDb *db, uint64_t channel_id, StrSlice topic);
ErrCode sdb_set_channel_description(ServerDb *db, uint64_t channel_id, StrSlice description);
ErrCode sdb_set_channel_visibility(ServerDb *db, uint64_t channel_id, uint8_t visibility);
ErrCode sdb_set_channel_archived(ServerDb *db, uint64_t channel_id, int64_t archived_at_ms);
ErrCode sdb_convert_group_dm(ServerDb *db, uint64_t channel_id, StrSlice name, uint64_t creator_id);
ErrCode sdb_delete_channel(ServerDb *db, uint64_t channel_id, int64_t now_ms);
ErrCode sdb_bump_member_epoch(ServerDb *db, uint64_t channel_id);

#endif
