#include "storage/db_blobs.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_BLOBS_SQL[] = {
    {SDB_STMT_INSERT_BLOB,
     "INSERT OR IGNORE INTO blobs (sha, size, created_at_ms) VALUES (?1, ?2, ?3);"},
    {SDB_STMT_INSERT_BLOB_OWNER,
     "INSERT OR IGNORE INTO blob_owners (sha, user_id) VALUES (?1, ?2);"},
    {SDB_STMT_BLOB_OWNED,
     "SELECT b.size FROM blob_owners o JOIN blobs b ON b.sha = o.sha "
     "WHERE o.sha = ?1 AND o.user_id = ?2;"},
    {SDB_STMT_BLOB_VISIBLE,
     "SELECT 1 FROM blob_owners WHERE sha = ?1 AND user_id = ?2 "
     "UNION ALL "
     "SELECT 1 FROM channel_blobs cb JOIN channel_members cm ON cm.channel_id = cb.channel_id "
     "WHERE cb.sha = ?1 AND cm.user_id = ?2 "
     "UNION ALL "
     "SELECT 1 FROM emotes WHERE sha = ?1 "
     "UNION ALL "
     "SELECT 1 FROM users WHERE avatar_small_sha = ?1 OR avatar_large_sha = ?1 LIMIT 1;"},
    {SDB_STMT_INSERT_CHANNEL_BLOB,
     "INSERT OR IGNORE INTO channel_blobs (channel_id, sha) VALUES (?1, ?2);"},
    {SDB_STMT_LOAD_USER_BLOB_BYTES,
     "SELECT o.user_id, SUM(b.size) FROM blob_owners o JOIN blobs b ON b.sha = o.sha "
     "GROUP BY o.user_id;"},
    {SDB_STMT_BLOB_REFERENCED,
     "SELECT 1 FROM channel_blobs WHERE sha = ?1 "
     "UNION ALL SELECT 1 FROM emotes WHERE sha = ?1 "
     "UNION ALL SELECT 1 FROM users WHERE avatar_small_sha = ?1 OR avatar_large_sha = ?1 LIMIT 1;"},
    {SDB_STMT_DELETE_BLOB_OWNERS,
     "DELETE FROM blob_owners WHERE sha = ?1;"},
    {SDB_STMT_DELETE_BLOB,
     "DELETE FROM blobs WHERE sha = ?1;"},
    {SDB_STMT_BLOB_TOTALS,
     "SELECT COUNT(*), COALESCE(SUM(size), 0) FROM blobs;"},
    {SDB_STMT_CHANNEL_BLOB_SHAS,
     "SELECT cb.sha, COALESCE(b.size, 0) FROM channel_blobs cb LEFT JOIN blobs b ON b.sha = cb.sha"
     " WHERE cb.channel_id = ?1 LIMIT ?2;"},
    {SDB_STMT_DELETE_CHANNEL_BLOB,
     "DELETE FROM channel_blobs WHERE channel_id = ?1 AND sha = ?2;"},
    {SDB_STMT_ORPHAN_BLOBS,
     "SELECT b.sha, b.size FROM blobs b WHERE b.created_at_ms < ?1"
     " AND NOT EXISTS (SELECT 1 FROM channel_blobs cb WHERE cb.sha = b.sha)"
     " AND NOT EXISTS (SELECT 1 FROM emotes e WHERE e.sha = b.sha)"
     " AND NOT EXISTS (SELECT 1 FROM users u WHERE u.avatar_small_sha = b.sha OR u.avatar_large_sha = b.sha)"
     " AND NOT EXISTS (SELECT 1 FROM scheduled_messages s WHERE s.blob_sha = b.sha)"
     " LIMIT ?2;"},
    {SDB_STMT_BLOB_OWNERS,
     "SELECT user_id FROM blob_owners WHERE sha = ?1 LIMIT ?2;"},
};

const SdbStmtTable SDB_TABLE_BLOBS = {SDB_BLOBS_SQL, sizeof(SDB_BLOBS_SQL) / sizeof(SDB_BLOBS_SQL[0])};

static int sdb_bind_sha_user(sqlite3_stmt *stmt, const uint8_t sha256[ATTACH_SHA256_BYTES],
                             uint64_t user_id) {
    int rc = sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    return rc;
}

static ErrCode sdb_query_sha_user(ServerDb *db, SdbStmt which, const uint8_t *sha256,
                                  uint64_t user_id, bool *out_found, int64_t *out_value) {
    if (db == NULL || sha256 == NULL || out_found == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    if (sdb_bind_sha_user(stmt, sha256, user_id) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    *out_found = (rc == SQLITE_ROW);
    if (*out_found && out_value != NULL) {
        *out_value = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

static ErrCode sdb_read_blob_refs(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, SdbBlobRef *out, size_t cap,
                                    size_t *out_count) {
    *out_count = 0;
    int rc = bind_rc;
    while (rc == SQLITE_OK && *out_count < cap && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const void *sha = sqlite3_column_blob(stmt, 0);
        rc = SQLITE_OK;
        if (sha == NULL || sqlite3_column_bytes(stmt, 0) != (int)ATTACH_SHA256_BYTES) {
            continue;
        }
        memcpy(out[*out_count].sha256, sha, ATTACH_SHA256_BYTES);
        out[*out_count].size = sdb_column_id(stmt, 1);
        (*out_count)++;
    }
    return sdb_finish_rows(db, stmt, (rc == SQLITE_OK || rc == SQLITE_ROW) ? SQLITE_DONE : rc);
}

ErrCode sdb_record_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                        uint64_t owner_id, int64_t now_ms) {
    if (db == NULL || sha256 == NULL || size == 0 || size > ATTACH_MAX_BYTES ||
        !sdb_id_fits(owner_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_BLOB);
    int rc = sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)size);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_INSERT_BLOB_OWNER);
    return sdb_step_write(db, stmt, sdb_bind_sha_user(stmt, sha256, owner_id), NULL);
}

ErrCode sdb_blob_owned(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                       bool *out_owned, uint64_t *out_size) {
    int64_t size = 0;
    ErrCode err = sdb_query_sha_user(db, SDB_STMT_BLOB_OWNED, sha256, user_id, out_owned, &size);
    if (err == ERR_OK && out_size != NULL) {
        *out_size = (size > 0) ? (uint64_t)size : 0u;
    }
    return err;
}

ErrCode sdb_blob_visible(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                         bool *out_visible) {
    return sdb_query_sha_user(db, SDB_STMT_BLOB_VISIBLE, sha256, user_id, out_visible, NULL);
}

ErrCode sdb_record_channel_blob(ServerDb *db, uint64_t channel_id,
                                const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (db == NULL || sha256 == NULL || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_CHANNEL_BLOB);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_load_user_blob_bytes(ServerDb *db, SdbUserBytesVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_USER_BLOB_BYTES);
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        uint64_t user_id = sdb_column_id(stmt, 0);
        uint64_t total_bytes = sdb_column_u64(stmt, 1);
        if (user_id != 0) {
            visit(user_id, total_bytes, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_blob_is_referenced(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], bool *out_referenced) {
    if (db == NULL || sha256 == NULL || out_referenced == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_BLOB_REFERENCED);
    if (sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    *out_referenced = (rc == SQLITE_ROW);
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_delete_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (db == NULL || sha256 == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_BLOB_OWNERS);
    ErrCode err = sdb_step_write(
        db, stmt, sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT), NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_DELETE_BLOB);
    return sdb_step_write(db, stmt, sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT),
                          NULL);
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

ErrCode sdb_channel_blob_shas(ServerDb *db, uint64_t channel_id, SdbBlobRef *out, size_t cap, size_t *out_count) {
    if (db == NULL || out == NULL || out_count == NULL || !sdb_id_fits(channel_id) || cap > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_CHANNEL_BLOB_SHAS);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)cap);
    }
    return sdb_read_blob_refs(db, stmt, rc, out, cap, out_count);
}

ErrCode sdb_delete_channel_blob(ServerDb *db, uint64_t channel_id, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (db == NULL || sha256 == NULL || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_CHANNEL_BLOB);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_sha(stmt, 2, sha256);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_orphan_blobs(ServerDb *db, int64_t created_before_ms, SdbBlobRef *out, size_t cap, size_t *out_count) {
    if (db == NULL || out == NULL || out_count == NULL || cap > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_ORPHAN_BLOBS);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)created_before_ms);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)cap);
    }
    return sdb_read_blob_refs(db, stmt, rc, out, cap, out_count);
}

ErrCode sdb_blob_owner_ids(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t *out, size_t cap,
                           size_t *out_count) {
    if (db == NULL || sha256 == NULL || out == NULL || out_count == NULL || cap > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_BLOB_OWNERS);
    int rc = sdb_bind_sha(stmt, 1, sha256);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)cap);
    }
    while (rc == SQLITE_OK && *out_count < cap && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        out[(*out_count)++] = sdb_column_id(stmt, 0);
        rc = SQLITE_OK;
    }
    return sdb_finish_rows(db, stmt, (rc == SQLITE_OK || rc == SQLITE_ROW) ? SQLITE_DONE : rc);
}
