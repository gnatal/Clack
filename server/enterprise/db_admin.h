#ifndef CLACK_SERVER_ENTERPRISE_DB_ADMIN_H
#define CLACK_SERVER_ENTERPRISE_DB_ADMIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_load_user_admin(ServerDb *db, SdbUserAdminVisitor visit, void *userdata);
ErrCode sdb_set_user_role(ServerDb *db, uint64_t user_id, uint8_t role);
ErrCode sdb_get_user_role(ServerDb *db, uint64_t user_id, bool *out_found, uint8_t *out_role, bool *out_is_disabled);
ErrCode sdb_set_user_banned(ServerDb *db, uint64_t user_id, int64_t banned_at_ms);
ErrCode sdb_set_user_quota(ServerDb *db, uint64_t user_id, uint64_t quota_bytes);
ErrCode sdb_set_user_sso_subject(ServerDb *db, uint64_t user_id, StrSlice subject);
ErrCode sdb_find_user_by_sso_subject(ServerDb *db, StrSlice subject, bool *out_found, uint64_t *out_user_id);
ErrCode sdb_load_channel_policies(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_channel_posting(ServerDb *db, uint64_t channel_id, uint8_t policy);
ErrCode sdb_load_channel_managers(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_channel_manager(ServerDb *db, uint64_t channel_id, uint64_t user_id, bool is_manager);
ErrCode sdb_load_retention(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_retention(ServerDb *db, uint64_t channel_id, uint32_t days, bool clear);
ErrCode sdb_load_barriers(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_barrier(ServerDb *db, uint64_t group_a, uint64_t group_b, bool is_set, int64_t now_ms);

#endif
