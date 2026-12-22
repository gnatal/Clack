#ifndef CLACK_SERVER_FEATURES_AUTH_DB_SESSIONS_H
#define CLACK_SERVER_FEATURES_AUTH_DB_SESSIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "storage/server_db.h"

ErrCode sdb_password_hash(ServerDb *db, uint64_t user_id, char out_hash[SDB_PASSWORD_HASH_CHARS], bool *out_has);
ErrCode sdb_set_password_hash(ServerDb *db, uint64_t user_id, const char *password_hash);
ErrCode sdb_insert_session(ServerDb *db, uint64_t user_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms, uint64_t *out_session_id);
ErrCode sdb_find_session(ServerDb *db, uint64_t session_id, bool *out_found, SdbSession *out_session);
ErrCode sdb_delete_session(ServerDb *db, uint64_t session_id);
ErrCode sdb_prune_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t keep);
ErrCode sdb_refresh_session(ServerDb *db, uint64_t session_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                            int64_t expires_at_ms);
ErrCode sdb_delete_user_sessions(ServerDb *db, uint64_t user_id);
ErrCode sdb_set_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms);
ErrCode sdb_take_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                            int64_t now_ms, bool *out_matches);
ErrCode sdb_get_totp(ServerDb *db, uint64_t user_id, bool *out_found, SdbTotp *out_totp);
ErrCode sdb_set_totp_pending(ServerDb *db, uint64_t user_id, const uint8_t secret[SDB_TOTP_SECRET_BYTES]);
ErrCode sdb_update_totp_state(ServerDb *db, uint64_t user_id, const SdbTotp *state);
ErrCode sdb_delete_totp(ServerDb *db, uint64_t user_id);
ErrCode sdb_set_recovery_codes(ServerDb *db, uint64_t user_id, const uint8_t (*hashes)[SDB_SECRET_HASH_BYTES],
                               uint32_t count);
ErrCode sdb_take_recovery_code(ServerDb *db, uint64_t user_id, const uint8_t hash[SDB_SECRET_HASH_BYTES],
                               bool *out_matched);
ErrCode sdb_get_key_backup(ServerDb *db, uint64_t user_id, bool *out_found, int64_t *out_updated_at_ms,
                           uint8_t *out_blob, size_t blob_cap, size_t *out_len);
ErrCode sdb_set_key_backup(ServerDb *db, uint64_t user_id, int64_t updated_at_ms, ByteSlice blob);
ErrCode sdb_delete_key_backup(ServerDb *db, uint64_t user_id);
ErrCode sdb_count_user_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t *out_count);

#endif
