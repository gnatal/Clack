// Part 15 (protocol v14): profile extras, account deletion, user groups,
// TOTP 2FA state and the opaque recovery-key identity backup. Every query is
// a prepared statement with bound parameters (see SDB_SQL in server_db.c).

#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "server_db_internal.h"

int sdb_bind_blob_or_null(sqlite3_stmt *stmt, int index, ByteSlice bytes) {
    if (bytes.len == 0 || bytes.ptr == NULL) {
        return sqlite3_bind_null(stmt, index);
    }
    if (bytes.len > (size_t)INT32_MAX) {
        return SQLITE_TOOBIG;
    }
    return sqlite3_bind_blob(stmt, index, bytes.ptr, (int)bytes.len, SQLITE_TRANSIENT);
}

static int sdb_bind_text(sqlite3_stmt *stmt, int index, StrSlice text) {
    if (text.len > (size_t)INT32_MAX) {
        return SQLITE_TOOBIG;
    }
    return sqlite3_bind_text(stmt, index, (text.len > 0) ? text.ptr : "", (int)text.len, SQLITE_TRANSIENT);
}

// One-parameter write keyed by user id.
static ErrCode sdb_write_user(ServerDb *db, SdbStmt which, uint64_t user_id) {
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    return sdb_step_write(db, stmt, rc, NULL);
}

// ===========================================================================
// Profiles and deletion
// ===========================================================================

ErrCode sdb_set_profile_extras(ServerDb *db, uint64_t user_id, ByteSlice extras, uint64_t revision) {
    if (db == NULL || !sdb_id_fits(user_id) || !sdb_id_fits(revision) || extras.len > 4096u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_PROFILE_EXTRAS);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_blob_or_null(stmt, 2, extras);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)revision);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static ErrCode sdb_deactivate_row(ServerDb *db, uint64_t user_id, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES],
                                  uint64_t revision, int64_t now_ms) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DEACTIVATE_USER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, token_hash, (int)SDB_TOKEN_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)revision);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)now_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_deactivate_user(ServerDb *db, uint64_t user_id, const uint8_t new_token_hash[SDB_TOKEN_HASH_BYTES],
                            uint64_t revision, int64_t now_ms) {
    if (db == NULL || new_token_hash == NULL || !sdb_id_fits(user_id) || !sdb_id_fits(revision)) {
        return ERR_INVALID_ARG;
    }
    static const SdbStmt CLEANUP[] = {
        SDB_STMT_DELETE_USER_SESSIONS,   SDB_STMT_DELETE_USER_MEMBERSHIPS, SDB_STMT_DELETE_USER_CURSORS,
        SDB_STMT_DELETE_USER_SCHEDULED,  SDB_STMT_DELETE_USER_BOOKMARKS,   SDB_STMT_DELETE_USER_SENDER_KEYS,
        SDB_STMT_DELETE_TOTP,            SDB_STMT_DELETE_RECOVERY_CODES,   SDB_STMT_DELETE_KEY_BACKUP,
        SDB_STMT_DELETE_RESET,           SDB_STMT_DELETE_USER_SIDEBAR,
    };
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_deactivate_row(db, user_id, new_token_hash, revision, now_ms);
    for (size_t i = 0; i < sizeof(CLEANUP) / sizeof(CLEANUP[0]) && err == ERR_OK; i++) {
        err = sdb_write_user(db, CLEANUP[i], user_id);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
    }
    return err;
}

// ===========================================================================
// User groups
// ===========================================================================

ErrCode sdb_load_user_groups(ServerDb *db, SdbUserGroupVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_USER_GROUPS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbUserGroup group = {0};
        group.id = sdb_column_id(stmt, 0);
        group.name = sdb_column_text(stmt, 1);
        group.creator_id = sdb_column_id(stmt, 2);
        const void *members = sqlite3_column_blob(stmt, 3);
        int members_len = sqlite3_column_bytes(stmt, 3);
        if (members != NULL && members_len > 0) {
            group.member_ids = bytes_make(members, (size_t)members_len);
        }
        visit(&group, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_insert_user_group(ServerDb *db, StrSlice name, uint64_t creator_id, int64_t now_ms,
                              ByteSlice member_ids, uint64_t *out_id) {
    if (db == NULL || out_id == NULL || name.len == 0 || !sdb_text_fits(name) || !sdb_id_fits(creator_id) ||
        member_ids.len > SDB_MAX_GROUP_MEMBER_IDS * 8u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_USER_GROUP);
    int rc = sdb_bind_text(stmt, 1, name);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now_ms);
    }
    if (rc == SQLITE_OK) {
        // An empty member list is stored as a zero-length blob, never NULL.
        rc = sqlite3_bind_blob(stmt, 4, (member_ids.len > 0) ? member_ids.ptr : (const void *)"",
                               (int)member_ids.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_update_user_group(ServerDb *db, uint64_t group_id, StrSlice name, ByteSlice member_ids) {
    if (db == NULL || !sdb_id_fits(group_id) || name.len == 0 || !sdb_text_fits(name) ||
        member_ids.len > SDB_MAX_GROUP_MEMBER_IDS * 8u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_UPDATE_USER_GROUP);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)group_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 2, name);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 3, (member_ids.len > 0) ? member_ids.ptr : (const void *)"",
                               (int)member_ids.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_user_group(ServerDb *db, uint64_t group_id) {
    if (db == NULL || !sdb_id_fits(group_id)) {
        return ERR_INVALID_ARG;
    }
    return sdb_write_user(db, SDB_STMT_DELETE_USER_GROUP, group_id);
}

// ===========================================================================
// TOTP
// ===========================================================================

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

// ===========================================================================
// Key backups
// ===========================================================================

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
