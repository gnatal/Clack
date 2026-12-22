#ifndef CLACK_SERVER_FEATURES_ACCOUNT_DB_USERS_H
#define CLACK_SERVER_FEATURES_ACCOUNT_DB_USERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_load_users(ServerDb *db, SdbUserVisitor visit, void *userdata);
ErrCode sdb_insert_user(ServerDb *db, StrSlice name, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES],
                        const char *password_hash, int64_t now_ms, uint64_t *out_id);
ErrCode sdb_set_profile(ServerDb *db, uint64_t user_id, StrSlice display_name, StrSlice status, StrSlice bio,
                        uint64_t revision);
ErrCode sdb_set_avatar(ServerDb *db, uint64_t user_id, const AvatarPair *avatar, uint64_t revision);
ErrCode sdb_find_user_id(ServerDb *db, StrSlice name, bool *out_found, uint64_t *out_user_id);
ErrCode sdb_set_user_e2ee_key(ServerDb *db, uint64_t user_id, const E2eePublicBundle *bundle);
ErrCode sdb_set_profile_extras(ServerDb *db, uint64_t user_id, ByteSlice extras, uint64_t revision);
ErrCode sdb_deactivate_user(ServerDb *db, uint64_t user_id, const uint8_t new_token_hash[SDB_TOKEN_HASH_BYTES],
                            uint64_t revision, int64_t now_ms);
ErrCode sdb_load_user_groups(ServerDb *db, SdbUserGroupVisitor visit, void *userdata);
ErrCode sdb_insert_user_group(ServerDb *db, StrSlice name, uint64_t creator_id, int64_t now_ms,
                              ByteSlice member_ids, uint64_t *out_id);
ErrCode sdb_update_user_group(ServerDb *db, uint64_t group_id, StrSlice name, ByteSlice member_ids);
ErrCode sdb_delete_user_group(ServerDb *db, uint64_t group_id);
ErrCode sdb_set_user_guest(ServerDb *db, uint64_t user_id, uint8_t guest_kind);
ErrCode sdb_insert_remote_user(ServerDb *db, StrSlice name, uint64_t global_id,
                               const uint8_t token_hash[SDB_TOKEN_HASH_BYTES], int64_t now_ms, uint64_t *out_id);

#endif
