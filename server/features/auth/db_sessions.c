#include "features/auth/db_sessions.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_SESSIONS_SQL[] = {
    {SDB_STMT_PASSWORD_HASH,
     "SELECT password_hash FROM users WHERE id = ?1;"},
    {SDB_STMT_SET_PASSWORD,
     "UPDATE users SET password_hash = ?2 WHERE id = ?1;"},
    {SDB_STMT_INSERT_SESSION,
     "INSERT INTO sessions (user_id, secret_hash, created_at_ms, expires_at_ms) VALUES (?1, ?2, ?3, ?4);"},
    {SDB_STMT_FIND_SESSION,
     "SELECT user_id, secret_hash, expires_at_ms FROM sessions WHERE id = ?1;"},
    {SDB_STMT_DELETE_SESSION,
     "DELETE FROM sessions WHERE id = ?1;"},
    {SDB_STMT_PRUNE_EXPIRED,
     "DELETE FROM sessions WHERE expires_at_ms <= ?1;"},
    {SDB_STMT_PRUNE_USER_SESSIONS,
     "DELETE FROM sessions WHERE user_id = ?1 AND id NOT IN "
     "(SELECT id FROM sessions WHERE user_id = ?1 ORDER BY id DESC LIMIT ?2);"},
    {SDB_STMT_REFRESH_SESSION,
     "UPDATE sessions SET secret_hash = ?2, expires_at_ms = ?3 WHERE id = ?1;"},
    {SDB_STMT_DELETE_USER_SESSIONS,
     "DELETE FROM sessions WHERE user_id = ?1;"},
    {SDB_STMT_SET_RESET,
     "INSERT OR REPLACE INTO password_resets (user_id, code_hash, created_at_ms, expires_at_ms)"
     " VALUES (?1, ?2, ?3, ?4);"},
    {SDB_STMT_FIND_RESET,
     "SELECT code_hash, expires_at_ms FROM password_resets WHERE user_id = ?1;"},
    {SDB_STMT_DELETE_RESET,
     "DELETE FROM password_resets WHERE user_id = ?1;"},
    {SDB_STMT_GET_TOTP,
     "SELECT secret, is_enabled, last_step, fail_count, fail_window_ms FROM user_totp WHERE user_id = ?1;"},
    {SDB_STMT_SET_TOTP_PENDING,
     "INSERT INTO user_totp (user_id, secret, is_enabled, last_step, fail_count, fail_window_ms)"
     " VALUES (?1, ?2, 0, 0, 0, 0)"
     " ON CONFLICT (user_id) DO UPDATE SET secret = excluded.secret, last_step = 0"
     " WHERE user_totp.is_enabled = 0;"},
    {SDB_STMT_UPDATE_TOTP_STATE,
     "UPDATE user_totp SET is_enabled = ?2, last_step = ?3, fail_count = ?4, fail_window_ms = ?5"
     " WHERE user_id = ?1;"},
    {SDB_STMT_INSERT_RECOVERY_CODE,
     "INSERT OR IGNORE INTO totp_recovery_codes (user_id, code_hash) VALUES (?1, ?2);"},
    {SDB_STMT_TAKE_RECOVERY_CODE,
     "DELETE FROM totp_recovery_codes WHERE user_id = ?1 AND code_hash = ?2;"},
    {SDB_STMT_GET_KEY_BACKUP,
     "SELECT updated_at_ms, blob FROM key_backups WHERE user_id = ?1;"},
    {SDB_STMT_SET_KEY_BACKUP,
     "INSERT INTO key_backups (user_id, updated_at_ms, blob) VALUES (?1, ?2, ?3)"
     " ON CONFLICT (user_id) DO UPDATE SET updated_at_ms = excluded.updated_at_ms, blob = excluded.blob;"},
    {SDB_STMT_COUNT_SESSIONS,
     "SELECT COUNT(*) FROM sessions WHERE user_id = ?1 AND expires_at_ms > ?2;"},
};

const SdbStmtTable SDB_TABLE_SESSIONS = {SDB_SESSIONS_SQL, sizeof(SDB_SESSIONS_SQL) / sizeof(SDB_SESSIONS_SQL[0])};

static ErrCode sdb_find_reset_code(ServerDb *db, uint64_t user_id, uint8_t out_hash[SDB_SECRET_HASH_BYTES],
                                   int64_t *out_expires_ms, bool *out_found) {
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_FIND_RESET);
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const void *hash = sqlite3_column_blob(stmt, 0);
        if (hash != NULL && sqlite3_column_bytes(stmt, 0) == (int)SDB_SECRET_HASH_BYTES) {
            memcpy(out_hash, hash, SDB_SECRET_HASH_BYTES);
            *out_expires_ms = sqlite3_column_int64(stmt, 1);
            *out_found = true;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_password_hash(ServerDb *db, uint64_t user_id, char out_hash[SDB_PASSWORD_HASH_CHARS], bool *out_has) {
    if (db == NULL || out_hash == NULL || out_has == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_has = false;
    out_hash[0] = '\0';
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_PASSWORD_HASH);
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW && sqlite3_column_type(stmt, 0) == SQLITE_TEXT) {
        StrSlice hash = sdb_column_text(stmt, 0);
        if (hash.len > 0 && hash.len < SDB_PASSWORD_HASH_CHARS) {
            memcpy(out_hash, hash.ptr, hash.len);
            out_hash[hash.len] = '\0';
            *out_has = true;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_set_password_hash(ServerDb *db, uint64_t user_id, const char *password_hash) {
    if (db == NULL || password_hash == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_PASSWORD);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 2, password_hash, -1, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_insert_session(ServerDb *db, uint64_t user_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms, uint64_t *out_session_id) {
    if (db == NULL || secret_hash == NULL || out_session_id == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_SESSION);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, secret_hash, (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, expires_at_ms);
    }
    return sdb_step_write(db, stmt, rc, out_session_id);
}

ErrCode sdb_find_session(ServerDb *db, uint64_t session_id, bool *out_found, SdbSession *out_session) {
    if (db == NULL || out_found == NULL || out_session == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    if (!sdb_id_fits(session_id)) {
        return ERR_OK;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_FIND_SESSION);
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)session_id) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const void *hash = sqlite3_column_blob(stmt, 1);
        if (hash != NULL && sqlite3_column_bytes(stmt, 1) == (int)SDB_SECRET_HASH_BYTES) {
            out_session->user_id = sdb_column_id(stmt, 0);
            memcpy(out_session->secret_hash, hash, SDB_SECRET_HASH_BYTES);
            out_session->expires_at_ms = sqlite3_column_int64(stmt, 2);
            *out_found = true;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_delete_session(ServerDb *db, uint64_t session_id) {
    if (db == NULL || !sdb_id_fits(session_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_SESSION);
    return sdb_step_write(db, stmt, sqlite3_bind_int64(stmt, 1, (sqlite3_int64)session_id), NULL);
}

ErrCode sdb_prune_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t keep) {
    if (db == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_PRUNE_EXPIRED);
    ErrCode err = sdb_step_write(db, stmt, sqlite3_bind_int64(stmt, 1, now_ms), NULL);
    if (err != ERR_OK || user_id == 0) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_PRUNE_USER_SESSIONS);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)keep);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_refresh_session(ServerDb *db, uint64_t session_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                            int64_t expires_at_ms) {
    if (db == NULL || secret_hash == NULL || !sdb_id_fits(session_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REFRESH_SESSION);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)session_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, secret_hash, (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, expires_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_user_sessions(ServerDb *db, uint64_t user_id) {
    if (db == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_USER_SESSIONS);
    return sdb_step_write(db, stmt, sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id), NULL);
}

ErrCode sdb_set_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms) {
    if (db == NULL || code_hash == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_RESET);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, code_hash, (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, expires_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_take_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                            int64_t now_ms, bool *out_matches) {
    if (db == NULL || code_hash == NULL || out_matches == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_matches = false;
    uint8_t stored[SDB_SECRET_HASH_BYTES];
    int64_t expires_ms = 0;
    bool found = false;
    ErrCode err = sdb_find_reset_code(db, user_id, stored, &expires_ms, &found);
    if (err != ERR_OK || !found) {
        return err;
    }
    bool is_expired = expires_ms <= now_ms;
    bool matches = !is_expired && crypto_bytes_equal(stored, code_hash, SDB_SECRET_HASH_BYTES);
    if (matches || is_expired) {
        sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_RESET);
        err = sdb_step_write(db, stmt, sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id), NULL);
    }
    *out_matches = matches && err == ERR_OK;
    return err;
}

ErrCode sdb_get_totp(ServerDb *db, uint64_t user_id, bool *out_found, SdbTotp *out_totp) {
    if (db == NULL || out_found == NULL || out_totp == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_GET_TOTP);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    ErrCode err = ERR_OK;
    if (rc == SQLITE_ROW) {
        const void *secret = sqlite3_column_blob(stmt, 0);
        if (secret == NULL || sqlite3_column_bytes(stmt, 0) != (int)SDB_TOTP_SECRET_BYTES) {
            err = ERR_DB;
        } else {
            SdbTotp totp = {0};
            memcpy(totp.secret, secret, SDB_TOTP_SECRET_BYTES);
            totp.is_enabled = sqlite3_column_int(stmt, 1) != 0;
            totp.last_step = sdb_column_id(stmt, 2);
            sqlite3_int64 fails = sqlite3_column_int64(stmt, 3);
            if (fails > 0) {
                totp.fail_count = (fails > 1000) ? 1000u : (uint32_t)fails;
            }
            totp.fail_window_ms = sqlite3_column_int64(stmt, 4);
            *out_totp = totp;
            *out_found = true;
            crypto_wipe(&totp, sizeof(totp));
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_set_totp_pending(ServerDb *db, uint64_t user_id, const uint8_t secret[SDB_TOTP_SECRET_BYTES]) {
    if (db == NULL || secret == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_TOTP_PENDING);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, secret, (int)SDB_TOTP_SECRET_BYTES, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_update_totp_state(ServerDb *db, uint64_t user_id, const SdbTotp *state) {
    if (db == NULL || state == NULL || !sdb_id_fits(user_id) || !sdb_id_fits(state->last_step)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_UPDATE_TOTP_STATE);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 2, state->is_enabled ? 1 : 0);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)state->last_step);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)state->fail_count);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)state->fail_window_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_totp(ServerDb *db, uint64_t user_id) {
    if (db == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_write_user(db, SDB_STMT_DELETE_TOTP, user_id);
    if (err == ERR_OK) {
        err = sdb_write_user(db, SDB_STMT_DELETE_RECOVERY_CODES, user_id);
    }
    return err;
}

ErrCode sdb_set_recovery_codes(ServerDb *db, uint64_t user_id, const uint8_t (*hashes)[SDB_SECRET_HASH_BYTES],
                               uint32_t count) {
    if (db == NULL || (hashes == NULL && count > 0) || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_write_user(db, SDB_STMT_DELETE_RECOVERY_CODES, user_id);
    for (uint32_t i = 0; i < count && err == ERR_OK; i++) {
        sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_RECOVERY_CODE);
        int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
        if (rc == SQLITE_OK) {
            rc = sqlite3_bind_blob(stmt, 2, hashes[i], (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
        }
        err = sdb_step_write(db, stmt, rc, NULL);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
    }
    return err;
}

ErrCode sdb_take_recovery_code(ServerDb *db, uint64_t user_id, const uint8_t hash[SDB_SECRET_HASH_BYTES],
                               bool *out_matched) {
    if (db == NULL || hash == NULL || out_matched == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_TAKE_RECOVERY_CODE);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, hash, (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    *out_matched = (err == ERR_OK) && sqlite3_changes(db->handle) == 1;
    return err;
}

ErrCode sdb_get_key_backup(ServerDb *db, uint64_t user_id, bool *out_found, int64_t *out_updated_at_ms,
                           uint8_t *out_blob, size_t blob_cap, size_t *out_len) {
    if (db == NULL || out_found == NULL || out_updated_at_ms == NULL || out_blob == NULL || out_len == NULL ||
        !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_GET_KEY_BACKUP);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    ErrCode err = ERR_OK;
    if (rc == SQLITE_ROW) {
        const void *blob = sqlite3_column_blob(stmt, 1);
        int len = sqlite3_column_bytes(stmt, 1);
        if (blob == NULL || len <= 0 || (size_t)len > blob_cap) {
            err = ERR_DB;
        } else {
            memcpy(out_blob, blob, (size_t)len);
            *out_len = (size_t)len;
            *out_updated_at_ms = sqlite3_column_int64(stmt, 0);
            *out_found = true;
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_set_key_backup(ServerDb *db, uint64_t user_id, int64_t updated_at_ms, ByteSlice blob) {
    if (db == NULL || !sdb_id_fits(user_id) || blob.ptr == NULL || blob.len == 0 ||
        blob.len > SDB_MAX_KEY_BACKUP_BYTES) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_KEY_BACKUP);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)updated_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 3, blob.ptr, (int)blob.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_key_backup(ServerDb *db, uint64_t user_id) {
    if (db == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    return sdb_write_user(db, SDB_STMT_DELETE_KEY_BACKUP, user_id);
}

ErrCode sdb_count_user_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t *out_count) {
    if (db == NULL || out_count == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_COUNT_SESSIONS);
    int rc = sdb_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)now_ms);
    }
    return sdb_count_row(stmt, rc, out_count);
}
