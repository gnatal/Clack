#include "server_db.h"

#include <sqlite3.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "core/log.h"

// Bump SDB_SCHEMA_VERSION and add a migration step when the schema changes;
// never edit an already-shipped step.
#define SDB_SCHEMA_VERSION 1

static const char *const SDB_SCHEMA_V1 =
    "CREATE TABLE users ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  name          TEXT    NOT NULL UNIQUE,"
    "  token_hash    BLOB    NOT NULL CHECK (length(token_hash) = 32),"
    "  created_at_ms INTEGER NOT NULL"
    ");"
    "CREATE TABLE channels ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  name          TEXT    NOT NULL UNIQUE,"
    "  created_by    INTEGER REFERENCES users(id),"
    "  created_at_ms INTEGER NOT NULL"
    ");"
    "CREATE TABLE channel_members ("
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  user_id       INTEGER NOT NULL REFERENCES users(id),"
    "  joined_at_ms  INTEGER NOT NULL,"
    "  PRIMARY KEY (channel_id, user_id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE messages ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  author_id     INTEGER NOT NULL REFERENCES users(id),"
    "  body          TEXT    NOT NULL,"
    "  sent_at_ms    INTEGER NOT NULL"
    ");"
    "CREATE INDEX messages_by_channel ON messages(channel_id, id);"
    "PRAGMA user_version = 1;";

typedef enum {
    SDB_STMT_LOAD_USERS,
    SDB_STMT_LOAD_CHANNELS,
    SDB_STMT_LOAD_MEMBERS,
    SDB_STMT_INSERT_USER,
    SDB_STMT_INSERT_CHANNEL,
    SDB_STMT_INSERT_MEMBER,
    SDB_STMT_INSERT_MESSAGE,
    SDB_STMT_MESSAGES_AFTER,
    SDB_STMT_COUNT,
} SdbStmt;

static const char *const SDB_SQL[SDB_STMT_COUNT] = {
    [SDB_STMT_LOAD_USERS] = "SELECT id, name, token_hash FROM users ORDER BY id;",
    [SDB_STMT_LOAD_CHANNELS] = "SELECT id, name FROM channels ORDER BY id;",
    [SDB_STMT_LOAD_MEMBERS] = "SELECT channel_id, user_id FROM channel_members;",
    [SDB_STMT_INSERT_USER] =
        "INSERT INTO users (name, token_hash, created_at_ms) VALUES (?1, ?2, ?3);",
    [SDB_STMT_INSERT_CHANNEL] =
        "INSERT INTO channels (name, created_by, created_at_ms) VALUES (?1, ?2, ?3);",
    [SDB_STMT_INSERT_MEMBER] =
        "INSERT OR IGNORE INTO channel_members (channel_id, user_id, joined_at_ms) "
        "VALUES (?1, ?2, ?3);",
    [SDB_STMT_INSERT_MESSAGE] =
        "INSERT INTO messages (channel_id, author_id, body, sent_at_ms) VALUES (?1, ?2, ?3, ?4);",
    [SDB_STMT_MESSAGES_AFTER] =
        "SELECT id, author_id, body, sent_at_ms FROM messages "
        "WHERE channel_id = ?1 AND id > ?2 ORDER BY id LIMIT ?3;",
};

struct ServerDb {
    sqlite3 *handle;
    sqlite3_stmt *stmts[SDB_STMT_COUNT];
};

// ===========================================================================
// Open / migrate
// ===========================================================================

static ErrCode sdb_exec(ServerDb *db, const char *sql) {
    // Only ever called with the compile-time constant strings in this file.
    char *message = NULL;
    if (sqlite3_exec(db->handle, sql, NULL, NULL, &message) != SQLITE_OK) {
        LOG_ERROR("sqlite exec failed: %s", message != NULL ? message : "?");
        sqlite3_free(message);
        return ERR_DB;
    }
    return ERR_OK;
}

static ErrCode sdb_migrate(ServerDb *db) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db->handle, "PRAGMA user_version;", -1, &stmt, NULL) != SQLITE_OK) {
        return ERR_DB;
    }
    int version = -1;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        version = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
    if (version < 0 || version > SDB_SCHEMA_VERSION) {
        LOG_ERROR("server database schema v%d is not supported (want <= v%d)", version,
                  SDB_SCHEMA_VERSION);
        return ERR_DB;
    }
    if (version < 1) {
        // One transaction so a crash cannot leave a half-created schema.
        ErrCode err = sdb_exec(db, "BEGIN;");
        if (err != ERR_OK) {
            return err;
        }
        err = sdb_exec(db, SDB_SCHEMA_V1);
        if (err != ERR_OK) {
            sdb_exec(db, "ROLLBACK;");
            return err;
        }
        return sdb_exec(db, "COMMIT;");
    }
    return ERR_OK;
}

static ErrCode sdb_prepare_all(ServerDb *db) {
    for (size_t i = 0; i < SDB_STMT_COUNT; i++) {
        if (sqlite3_prepare_v2(db->handle, SDB_SQL[i], -1, &db->stmts[i], NULL) != SQLITE_OK) {
            LOG_ERROR("sqlite prepare failed: %s", sqlite3_errmsg(db->handle));
            return ERR_DB;
        }
    }
    return ERR_OK;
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
        // The file holds token hashes: keep it private to the server's user.
        if (path[0] != ':') {
            chmod(path, S_IRUSR | S_IWUSR);
        }
        err = sdb_exec(db, "PRAGMA journal_mode = WAL;");
    } else {
        LOG_ERROR("could not open server database: %s", sqlite3_errmsg(db->handle));
    }
    if (err == ERR_OK) {
        err = sdb_exec(db, "PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON;");
    }
    if (err == ERR_OK) {
        err = sdb_migrate(db);
    }
    if (err == ERR_OK) {
        err = sdb_prepare_all(db);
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
        sqlite3_finalize(ctx->stmts[i]);  // NULL-safe.
    }
    sqlite3_close(ctx->handle);
    free(ctx);
    *db = NULL;
}

// ===========================================================================
// Helpers
// ===========================================================================

static sqlite3_stmt *sdb_stmt(ServerDb *db, SdbStmt which) {
    sqlite3_stmt *stmt = db->stmts[which];
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return stmt;
}

static StrSlice sdb_column_text(sqlite3_stmt *stmt, int column) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    int bytes = sqlite3_column_bytes(stmt, column);
    if (text == NULL || bytes < 0) {
        return str_make("", 0);
    }
    return str_make((const char *)text, (size_t)bytes);
}

static uint64_t sdb_column_id(sqlite3_stmt *stmt, int column) {
    sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    return (value > 0) ? (uint64_t)value : 0u;
}

static bool sdb_id_fits(uint64_t id) {
    return id <= (uint64_t)INT64_MAX;
}

static bool sdb_text_fits(StrSlice s) {
    return s.len <= (size_t)INT32_MAX;
}

// Runs a write statement whose parameters are already bound.
static ErrCode sdb_step_write(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, uint64_t *out_id) {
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

// ===========================================================================
// Loads (startup only)
// ===========================================================================

ErrCode sdb_load_users(ServerDb *db, SdbUserVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_USERS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const void *hash = sqlite3_column_blob(stmt, 2);
        if (hash == NULL || sqlite3_column_bytes(stmt, 2) != (int)SDB_TOKEN_HASH_BYTES) {
            LOG_WARN("skipping user row with a malformed token hash");
            continue;
        }
        SdbUser user = {.id = sdb_column_id(stmt, 0), .name = sdb_column_text(stmt, 1),
                        .token_hash = hash};
        visit(&user, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_load_channels(ServerDb *db, SdbChannelVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_CHANNELS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbChannel channel = {.id = sdb_column_id(stmt, 0), .name = sdb_column_text(stmt, 1)};
        visit(&channel, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_load_members(ServerDb *db, SdbMemberVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_MEMBERS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        visit(sdb_column_id(stmt, 0), sdb_column_id(stmt, 1), userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

// ===========================================================================
// Writes
// ===========================================================================

ErrCode sdb_insert_user(ServerDb *db, StrSlice name, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES],
                        int64_t now_ms, uint64_t *out_id) {
    if (db == NULL || token_hash == NULL || out_id == NULL || !sdb_text_fits(name)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_USER);
    int rc = sqlite3_bind_text(stmt, 1, name.ptr, (int)name.len, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, token_hash, (int)SDB_TOKEN_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_insert_channel(ServerDb *db, StrSlice name, uint64_t creator_id, int64_t now_ms,
                           uint64_t *out_id) {
    if (db == NULL || out_id == NULL || !sdb_text_fits(name) || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_CHANNEL);
    int rc = sqlite3_bind_text(stmt, 1, name.ptr, (int)name.len, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = (creator_id == 0) ? sqlite3_bind_null(stmt, 2)
                               : sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_insert_member(ServerDb *db, uint64_t channel_id, uint64_t user_id, int64_t now_ms) {
    if (db == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_MEMBER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_insert_message(ServerDb *db, uint64_t channel_id, uint64_t author_id, StrSlice body,
                           int64_t sent_at_ms, uint64_t *out_id) {
    if (db == NULL || out_id == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(author_id) ||
        !sdb_text_fits(body)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_MESSAGE);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)author_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 3, body.ptr, (int)body.len, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, sent_at_ms);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

// ===========================================================================
// Reads
// ===========================================================================

ErrCode sdb_visit_messages_after(ServerDb *db, uint64_t channel_id, uint64_t after_id,
                                 uint32_t limit, SdbMessageVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MESSAGES_AFTER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)after_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    if (rc != SQLITE_OK) {
        return ERR_DB;
    }
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbMessage msg = {
            .id = sdb_column_id(stmt, 0),
            .channel_id = channel_id,
            .author_id = sdb_column_id(stmt, 1),
            .body = sdb_column_text(stmt, 2),
            .sent_at_ms = sqlite3_column_int64(stmt, 3),
        };
        if (!visit(&msg, userdata)) {
            rc = SQLITE_DONE;
            break;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}
