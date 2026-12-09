// Workspace invites (Part 13, protocol v12), backups and health checks.
// Every query is a prepared statement with bound parameters.

#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "server_db_internal.h"

bool sdb_invite_is_usable(const SdbInvite *invite, int64_t now_ms) {
    if (invite == NULL || invite->is_revoked) {
        return false;
    }
    if (invite->expires_at_ms != 0 && invite->expires_at_ms <= now_ms) {
        return false;
    }
    return invite->max_uses == 0 || invite->uses_count < invite->max_uses;
}

ErrCode sdb_insert_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t creator_id,
                          int64_t now_ms, int64_t expires_at_ms, uint32_t max_uses, uint64_t *out_id) {
    if (db == NULL || code_hash == NULL || !sdb_id_fits(creator_id) || expires_at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_INVITE);
    int rc = sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, expires_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)max_uses);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

static uint32_t sdb_column_u32(sqlite3_stmt *stmt, int column) {
    sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    if (value <= 0) {
        return 0;
    }
    return (value > (sqlite3_int64)UINT32_MAX) ? UINT32_MAX : (uint32_t)value;
}

// Columns: id, code_hash, creator_id, created_at_ms, expires_at_ms,
// max_uses, uses_count, revoked. Rows are validated like any stored input.
static bool sdb_read_invite(sqlite3_stmt *stmt, SdbInvite *out) {
    SdbInvite inv = {0};
    inv.id = sdb_column_id(stmt, 0);
    const void *hash = sqlite3_column_blob(stmt, 1);
    if (inv.id == 0 || hash == NULL || sqlite3_column_bytes(stmt, 1) != (int)SDB_INVITE_HASH_BYTES) {
        return false;
    }
    memcpy(inv.code_hash, hash, SDB_INVITE_HASH_BYTES);
    inv.creator_id = sdb_column_id(stmt, 2);
    inv.created_at_ms = sqlite3_column_int64(stmt, 3);
    inv.expires_at_ms = sqlite3_column_int64(stmt, 4);
    inv.max_uses = sdb_column_u32(stmt, 5);
    inv.uses_count = sdb_column_u32(stmt, 6);
    inv.is_revoked = sqlite3_column_int(stmt, 7) != 0;
    if (inv.created_at_ms < 0 || inv.expires_at_ms < 0) {
        return false;
    }
    *out = inv;
    return true;
}

ErrCode sdb_find_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found,
                        SdbInvite *out_invite) {
    if (db == NULL || code_hash == NULL || out_found == NULL || out_invite == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_FIND_INVITE);
    if (sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    ErrCode err = ERR_OK;
    if (rc == SQLITE_ROW) {
        SdbInvite inv = {0};
        // The index found it; the constant-time compare is what decides.
        if (sdb_read_invite(stmt, &inv) &&
            crypto_bytes_equal(inv.code_hash, code_hash, SDB_INVITE_HASH_BYTES)) {
            *out_invite = inv;
            *out_found = true;
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_redeem_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                          int64_t now_ms, bool *out_redeemed) {
    if (db == NULL || code_hash == NULL || out_redeemed == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_redeemed = false;
    bool found = false;
    SdbInvite inv = {0};
    ErrCode err = sdb_find_invite(db, code_hash, &found, &inv);
    if (err != ERR_OK || !found) {
        return err;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REDEEM_INVITE);
    int rc = sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, now_ms);
    }
    err = sdb_step_write(db, stmt, rc, NULL);
    if (err != ERR_OK || sqlite3_changes(db->handle) != 1) {
        return err;  // Expired, revoked or used up meanwhile.
    }
    *out_redeemed = true;
    if (user_id == 0) {
        return ERR_OK;
    }
    stmt = sdb_stmt(db, SDB_STMT_INSERT_REDEMPTION);
    rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)inv.id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_revoke_invite(ServerDb *db, uint64_t invite_id, uint64_t creator_id, bool *out_found) {
    if (db == NULL || out_found == NULL || invite_id == 0 || !sdb_id_fits(invite_id) || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REVOKE_INVITE);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)invite_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    *out_found = err == ERR_OK && sqlite3_changes(db->handle) == 1;
    return err;
}

ErrCode sdb_revoke_invite_by_hash(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found) {
    if (db == NULL || code_hash == NULL || out_found == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REVOKE_INVITE_BY_HASH);
    int rc = sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT);
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    *out_found = err == ERR_OK && sqlite3_changes(db->handle) == 1;
    return err;
}

ErrCode sdb_visit_invites(ServerDb *db, uint64_t creator_id, uint64_t after_id, uint32_t limit,
                          SdbInviteVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(creator_id) || !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LIST_INVITES);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)creator_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)after_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    if (rc != SQLITE_OK) {
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbInvite inv = {0};
        if (sdb_read_invite(stmt, &inv) && !visit(&inv, userdata)) {
            break;
        }
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_count_users(ServerDb *db, uint64_t *out_count) {
    if (db == NULL || out_count == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_COUNT_USERS);
    ErrCode err = ERR_DB;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        sqlite3_int64 n = sqlite3_column_int64(stmt, 0);
        *out_count = (n > 0) ? (uint64_t)n : 0u;
        err = ERR_OK;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_blob_totals(ServerDb *db, uint64_t *out_files, uint64_t *out_bytes) {
    if (db == NULL || out_files == NULL || out_bytes == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_BLOB_TOTALS);
    ErrCode err = ERR_DB;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        sqlite3_int64 files = sqlite3_column_int64(stmt, 0);
        sqlite3_int64 bytes = sqlite3_column_int64(stmt, 1);
        *out_files = (files > 0) ? (uint64_t)files : 0u;
        *out_bytes = (bytes > 0) ? (uint64_t)bytes : 0u;
        err = ERR_OK;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_ping(ServerDb *db) {
    if (db == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_PING);
    ErrCode err = (sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_int(stmt, 0) == 1) ? ERR_OK : ERR_DB;
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_begin(ServerDb *db) {
    return (db != NULL) ? sdb_exec(db, "BEGIN IMMEDIATE;") : ERR_INVALID_ARG;
}

ErrCode sdb_commit(ServerDb *db) {
    return (db != NULL) ? sdb_exec(db, "COMMIT;") : ERR_INVALID_ARG;
}

void sdb_rollback(ServerDb *db) {
    if (db != NULL) {
        (void)sdb_exec(db, "ROLLBACK;");
    }
}

// SQLite's online backup API copies a consistent snapshot page by page while
// the hub keeps writing (WAL readers never block the writer).
ErrCode sdb_backup_to(ServerDb *db, const char *dest_path) {
    if (db == NULL || dest_path == NULL || dest_path[0] == '\0') {
        return ERR_INVALID_ARG;
    }
    sqlite3 *dest = NULL;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    if (sqlite3_open_v2(dest_path, &dest, flags, NULL) != SQLITE_OK) {
        LOG_ERROR("backup: cannot create %s: %s", dest_path, sqlite3_errmsg(dest));
        sqlite3_close(dest);
        return ERR_IO;
    }
    ErrCode err = ERR_DB;
    sqlite3_backup *backup = sqlite3_backup_init(dest, "main", db->handle, "main");
    if (backup != NULL) {
        int rc = SQLITE_OK;
        uint32_t busy_waits = 0;
        // Small steps with short sleeps let a running hub keep writing; a
        // database locked for over ~30 s fails the backup instead of hanging.
        do {
            rc = sqlite3_backup_step(backup, 256);
            if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) {
                busy_waits++;
                sqlite3_sleep(20);
            }
        } while ((rc == SQLITE_OK || rc == SQLITE_BUSY || rc == SQLITE_LOCKED) && busy_waits < 1500u);
        if (sqlite3_backup_finish(backup) == SQLITE_OK && rc == SQLITE_DONE) {
            err = ERR_OK;
        }
    }
    if (err != ERR_OK) {
        LOG_ERROR("backup: sqlite online backup failed: %s", sqlite3_errmsg(dest));
    }
    // A self-contained file: no -wal/-shm companions, so it can be copied
    // anywhere and verified read-only.
    if (err == ERR_OK && sqlite3_exec(dest, "PRAGMA journal_mode=DELETE", NULL, NULL, NULL) != SQLITE_OK) {
        err = ERR_DB;
    }
    sqlite3_close(dest);
    return err;
}

// Opened read-only: verifying a backup never modifies it.
ErrCode sdb_check_integrity(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return ERR_INVALID_ARG;
    }
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return ERR_IO;
    }
    sqlite3_stmt *stmt = NULL;
    ErrCode err = ERR_DB;
    if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char *result = sqlite3_column_text(stmt, 0);
        bool is_ok = result != NULL && strcmp((const char *)result, "ok") == 0;
        err = is_ok ? ERR_OK : ERR_DB;
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return err;
}
