#include "storage/server_db.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "platform/plat_fs.h"
#include "platform/plat_paths.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_CORE_SQL[] = {
    {SDB_STMT_META_GET,
     "SELECT value FROM hub_meta WHERE key = ?1;"},
    {SDB_STMT_META_SET,
     "INSERT OR REPLACE INTO hub_meta (key, value) VALUES (?1, ?2);"},
    {SDB_STMT_PING,
     "SELECT 1;"},
};

const SdbStmtTable SDB_TABLE_CORE = {SDB_CORE_SQL, sizeof(SDB_CORE_SQL) / sizeof(SDB_CORE_SQL[0])};

static const SdbStmtTable *const SDB_TABLES[] = {
    &SDB_TABLE_CORE,
    &SDB_TABLE_BLOBS,
    &SDB_TABLE_USERS,
    &SDB_TABLE_SESSIONS,
    &SDB_TABLE_INVITES,
    &SDB_TABLE_CHANNELS,
    &SDB_TABLE_MESSAGES,
    &SDB_TABLE_EMOJI,
    &SDB_TABLE_PRODUCTIVITY,
    &SDB_TABLE_DOCS,
    &SDB_TABLE_ADMIN,
    &SDB_TABLE_AUDIT,
    &SDB_TABLE_REPORTS,
    &SDB_TABLE_APPS,
};

static ErrCode sdb_prepare_table(ServerDb *db, const SdbStmtTable *table) {
    for (size_t i = 0; i < table->count; i++) {
        SdbStmt id = table->items[i].id;
        if ((size_t)id >= SDB_STMT_COUNT || db->stmts[id] != NULL) {
            LOG_ERROR("statement %d is out of range or registered twice", (int)id);
            return ERR_DB;
        }
        if (sqlite3_prepare_v2(db->handle, table->items[i].sql, -1, &db->stmts[id], NULL) != SQLITE_OK) {
            LOG_ERROR("sqlite prepare failed: %s", sqlite3_errmsg(db->handle));
            return ERR_DB;
        }
    }
    return ERR_OK;
}

static ErrCode sdb_prepare_all(ServerDb *db) {
    for (size_t i = 0; i < sizeof(SDB_TABLES) / sizeof(SDB_TABLES[0]); i++) {
        ErrCode err = sdb_prepare_table(db, SDB_TABLES[i]);
        if (err != ERR_OK) {
            return err;
        }
    }
    for (size_t i = 0; i < SDB_STMT_COUNT; i++) {
        if (db->stmts[i] == NULL) {
            LOG_ERROR("statement %zu has no SQL", i);
            return ERR_DB;
        }
    }
    return ERR_OK;
}

ErrCode sdb_exec(ServerDb *db, const char *sql) {
    char *message = NULL;
    if (sqlite3_exec(db->handle, sql, NULL, NULL, &message) != SQLITE_OK) {
        LOG_ERROR("sqlite exec failed: %s", message != NULL ? message : "?");
        sqlite3_free(message);
        return ERR_DB;
    }
    return ERR_OK;
}

static void sdb_make_private(const char *path) {
    static const char *const SUFFIXES[] = {"", "-wal", "-shm"};
    char file[PLAT_PATH_MAX_BYTES + 8u];
    for (size_t i = 0; i < sizeof(SUFFIXES) / sizeof(SUFFIXES[0]); i++) {
        int n = snprintf(file, sizeof(file), "%s%s", path, SUFFIXES[i]);
        if (n > 0 && (size_t)n < sizeof(file) && plat_path_exists(file)) {
            plat_chmod_private_file(file);
        }
    }
}

ErrCode sdb_open(const char *path, ServerDb **out_db) {
    if (path == NULL || out_db == NULL) {
        return ERR_INVALID_ARG;
    }
    ServerDb *db = calloc(1, sizeof(*db));
    if (db == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_DB;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    if (sqlite3_open_v2(path, &db->handle, flags, NULL) == SQLITE_OK) {
        if (path[0] != ':') {
            plat_chmod_private_file(path);
        }
        err = sdb_exec(db, "PRAGMA journal_mode = WAL;");
    } else {
        LOG_ERROR("could not open server database: %s", sqlite3_errmsg(db->handle));
    }
    if (err == ERR_OK) {
        err = sdb_exec(db, "PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON; PRAGMA busy_timeout = 1000;");
    }
    if (err == ERR_OK) {
        err = sdb_migrate(db);
    }
    if (err == ERR_OK) {
        err = sdb_prepare_all(db);
    }
    if (err == ERR_OK && path[0] != ':') {
        sdb_make_private(path);
    }
    if (err != ERR_OK) {
        sdb_close(&db);
        return err;
    }
    *out_db = db;
    return ERR_OK;
}

void sdb_close(ServerDb **db) {
    if (db == NULL || *db == NULL) {
        return;
    }
    ServerDb *ctx = *db;
    for (size_t i = 0; i < SDB_STMT_COUNT; i++) {
        sqlite3_finalize(ctx->stmts[i]);
    }
    sqlite3_close(ctx->handle);
    free(ctx);
    *db = NULL;
}

sqlite3_stmt *sdb_stmt(ServerDb *db, SdbStmt which) {
    sqlite3_stmt *stmt = db->stmts[which];
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return stmt;
}

StrSlice sdb_column_text(sqlite3_stmt *stmt, int column) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    int bytes = sqlite3_column_bytes(stmt, column);
    if (text == NULL || bytes < 0) {
        return str_make("", 0);
    }
    return str_make((const char *)text, (size_t)bytes);
}

uint64_t sdb_column_id(sqlite3_stmt *stmt, int column) {
    sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    return (value > 0) ? (uint64_t)value : 0u;
}

bool sdb_id_fits(uint64_t id) {
    return id <= (uint64_t)INT64_MAX;
}

bool sdb_text_fits(StrSlice s) {
    return s.len <= (size_t)INT32_MAX;
}

ErrCode sdb_step_write(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, uint64_t *out_id) {
    int rc = (bind_rc == SQLITE_OK) ? sqlite3_step(stmt) : bind_rc;
    sqlite3_reset(stmt);
    if (rc != SQLITE_DONE) {
        LOG_ERROR("server db write failed: %s", sqlite3_errmsg(db->handle));
        return (rc == SQLITE_CONSTRAINT) ? ERR_ALREADY_EXISTS : ERR_DB;
    }
    if (out_id != NULL) {
        *out_id = (uint64_t)sqlite3_last_insert_rowid(db->handle);
    }
    return ERR_OK;
}

uint64_t sdb_column_u64(sqlite3_stmt *stmt, int column) {
    sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    return (value > 0) ? (uint64_t)value : 0u;
}

ErrCode sdb_meta_get(ServerDb *db, const char *key, uint8_t *out, size_t len, bool *out_found) {
    if (db == NULL || key == NULL || out == NULL || out_found == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_META_GET);
    if (sqlite3_bind_text(stmt, 1, key, -1, SQLITE_TRANSIENT) != SQLITE_OK) {
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const void *value = sqlite3_column_blob(stmt, 0);
        if (value == NULL || sqlite3_column_bytes(stmt, 0) != (int)len) {
            err = ERR_BUFFER_TOO_SMALL;
        } else {
            memcpy(out, value, len);
            *out_found = true;
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_meta_set(ServerDb *db, const char *key, ByteSlice value) {
    if (db == NULL || key == NULL || value.ptr == NULL || value.len == 0 || value.len > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_META_SET);
    int rc = sqlite3_bind_text(stmt, 1, key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, value.ptr, (int)value.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

uint32_t sdb_column_u32(sqlite3_stmt *stmt, int column) {
    sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    if (value <= 0) {
        return 0;
    }
    return (value > (sqlite3_int64)UINT32_MAX) ? UINT32_MAX : (uint32_t)value;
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
    plat_chmod_private_file(dest_path);
    ErrCode err = ERR_DB;
    sqlite3_backup *backup = sqlite3_backup_init(dest, "main", db->handle, "main");
    if (backup != NULL) {
        int rc = SQLITE_OK;
        uint32_t busy_waits = 0;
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
    if (err == ERR_OK && sqlite3_exec(dest, "PRAGMA journal_mode=DELETE", NULL, NULL, NULL) != SQLITE_OK) {
        err = ERR_DB;
    }
    sqlite3_close(dest);
    return err;
}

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

int sdb_bind_pair(sqlite3_stmt *stmt, uint64_t first, uint64_t second) {
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)first);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)second);
    }
    return rc;
}

int sdb_bind_blob_or_null(sqlite3_stmt *stmt, int index, ByteSlice bytes) {
    if (bytes.len == 0 || bytes.ptr == NULL) {
        return sqlite3_bind_null(stmt, index);
    }
    if (bytes.len > (size_t)INT32_MAX) {
        return SQLITE_TOOBIG;
    }
    return sqlite3_bind_blob(stmt, index, bytes.ptr, (int)bytes.len, SQLITE_TRANSIENT);
}

int sdb_bind_text(sqlite3_stmt *stmt, int index, StrSlice text) {
    if (text.len > (size_t)INT32_MAX) {
        return SQLITE_TOOBIG;
    }
    return sqlite3_bind_text(stmt, index, (text.len > 0) ? text.ptr : "", (int)text.len, SQLITE_TRANSIENT);
}

uint64_t sdb_read_u64_be(const uint8_t *p) {
    uint64_t value = 0;
    for (size_t i = 0; i < 8u; i++) {
        value = (value << 8) | (uint64_t)p[i];
    }
    return value;
}

int sdb_bind_id(sqlite3_stmt *stmt, int index, uint64_t id) {
    return sqlite3_bind_int64(stmt, index, (sqlite3_int64)id);
}

int sdb_bind_sha(sqlite3_stmt *stmt, int index, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    return sqlite3_bind_blob(stmt, index, sha256, ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
}

ErrCode sdb_write_ids(ServerDb *db, SdbStmt which, uint64_t a, uint64_t b) {
    if (db == NULL || !sdb_id_fits(a) || !sdb_id_fits(b)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    int rc = sdb_bind_id(stmt, 1, a);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, b);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_finish_rows(ServerDb *db, sqlite3_stmt *stmt, int rc) {
    sqlite3_reset(stmt);
    if (rc != SQLITE_DONE) {
        LOG_ERROR("server db read failed: %s", sqlite3_errmsg(db->handle));
        return ERR_DB;
    }
    return ERR_OK;
}

ErrCode sdb_visit_pairs(ServerDb *db, SdbStmt which, SdbIdPairVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    int rc = SQLITE_DONE;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        visit(sdb_column_id(stmt, 0), sdb_column_id(stmt, 1), userdata);
    }
    return sdb_finish_rows(db, stmt, rc);
}

ErrCode sdb_count_row(sqlite3_stmt *stmt, int bind_rc, uint32_t *out_count) {
    int rc = (bind_rc == SQLITE_OK) ? sqlite3_step(stmt) : bind_rc;
    if (rc != SQLITE_ROW) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    sqlite3_int64 n = sqlite3_column_int64(stmt, 0);
    *out_count = (n > 0 && n <= (sqlite3_int64)UINT32_MAX) ? (uint32_t)n : 0u;
    sqlite3_reset(stmt);
    return ERR_OK;
}

bool sdb_copy_hash(sqlite3_stmt *stmt, int column, uint8_t out[SDB_AUDIT_HASH_BYTES]) {
    const void *blob = sqlite3_column_blob(stmt, column);
    if (blob == NULL || sqlite3_column_bytes(stmt, column) != (int)SDB_AUDIT_HASH_BYTES) {
        memset(out, 0, SDB_AUDIT_HASH_BYTES);
        return false;
    }
    memcpy(out, blob, SDB_AUDIT_HASH_BYTES);
    return true;
}

uint8_t sdb_column_u8(sqlite3_stmt *stmt, int column) {
    int v = sqlite3_column_int(stmt, column);
    return (v >= 0 && v <= 255) ? (uint8_t)v : 0xFFu;
}
