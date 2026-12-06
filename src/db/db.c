#include "db/db.h"

#include <sqlite3.h>
#include <stdlib.h>

#include "core/log.h"

// Schema version 1. Bump DB_SCHEMA_VERSION and add a migration step when the
// schema changes; never edit an already-shipped step.
#define DB_SCHEMA_VERSION 1

static const char *const DB_SCHEMA_V1 =
    "CREATE TABLE IF NOT EXISTS messages ("
    "  id             INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  is_outgoing    INTEGER NOT NULL CHECK (is_outgoing IN (0, 1)),"
    "  author         TEXT    NOT NULL,"
    "  body           TEXT    NOT NULL,"
    "  sent_at_ms     INTEGER NOT NULL,"
    "  received_at_ms INTEGER NOT NULL"
    ");";

static const char *const SQL_INSERT_MESSAGE =
    "INSERT INTO messages (is_outgoing, author, body, sent_at_ms, received_at_ms) "
    "VALUES (?1, ?2, ?3, ?4, ?5);";

// Newest N rows, returned oldest-first for display.
static const char *const SQL_LOAD_RECENT =
    "SELECT is_outgoing, author, body, sent_at_ms, received_at_ms FROM ("
    "  SELECT * FROM messages ORDER BY id DESC LIMIT ?1"
    ") ORDER BY id ASC;";

struct DbContext {
    sqlite3 *handle;
    sqlite3_stmt *insert_message;
    sqlite3_stmt *load_recent;
};

static ErrCode db_exec(DbContext *db, const char *sql) {
    // Only ever called with the compile-time constant strings above.
    char *message = NULL;
    if (sqlite3_exec(db->handle, sql, NULL, NULL, &message) != SQLITE_OK) {
        LOG_ERROR("sqlite exec failed: %s", message != NULL ? message : "?");
        sqlite3_free(message);
        return ERR_DB;
    }
    return ERR_OK;
}

static ErrCode db_get_user_version(DbContext *db, int *out_version) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db->handle, "PRAGMA user_version;", -1, &stmt, NULL) != SQLITE_OK) {
        return ERR_DB;
    }
    ErrCode err = ERR_DB;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        *out_version = sqlite3_column_int(stmt, 0);
        err = ERR_OK;
    }
    sqlite3_finalize(stmt);
    return err;
}

static ErrCode db_migrate(DbContext *db) {
    int version = 0;
    ErrCode err = db_get_user_version(db, &version);
    if (err != ERR_OK) {
        return err;
    }
    if (version > DB_SCHEMA_VERSION) {
        LOG_ERROR("database schema v%d is newer than this build (v%d)", version, DB_SCHEMA_VERSION);
        return ERR_DB;
    }
    if (version < 1) {
        err = db_exec(db, DB_SCHEMA_V1);
        if (err == ERR_OK) {
            err = db_exec(db, "PRAGMA user_version = 1;");
        }
    }
    return err;
}

static ErrCode db_configure(DbContext *db) {
    // WAL keeps readers and the writer from blocking each other and makes
    // small inserts cheap; NORMAL sync is durable across app crashes.
    ErrCode err = db_exec(db, "PRAGMA journal_mode = WAL;");
    if (err == ERR_OK) {
        err = db_exec(db, "PRAGMA synchronous = NORMAL;");
    }
    if (err == ERR_OK) {
        err = db_exec(db, "PRAGMA foreign_keys = ON;");
    }
    return err;
}

static ErrCode db_prepare_statements(DbContext *db) {
    if (sqlite3_prepare_v2(db->handle, SQL_INSERT_MESSAGE, -1, &db->insert_message, NULL) != SQLITE_OK ||
        sqlite3_prepare_v2(db->handle, SQL_LOAD_RECENT, -1, &db->load_recent, NULL) != SQLITE_OK) {
        LOG_ERROR("sqlite prepare failed: %s", sqlite3_errmsg(db->handle));
        return ERR_DB;
    }
    return ERR_OK;
}

ErrCode db_open(const char *path, DbContext **out_db) {
    if (path == NULL || out_db == NULL) {
        return ERR_INVALID_ARG;
    }
    DbContext *db = calloc(1, sizeof(*db));
    if (db == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_OK;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    if (sqlite3_open_v2(path, &db->handle, flags, NULL) != SQLITE_OK) {
        LOG_ERROR("could not open database: %s", sqlite3_errmsg(db->handle));
        err = ERR_DB;
        goto cleanup;
    }
    err = db_configure(db);
    if (err == ERR_OK) {
        err = db_migrate(db);
    }
    if (err == ERR_OK) {
        err = db_prepare_statements(db);
    }

cleanup:
    if (err != ERR_OK) {
        db_close(&db);
        return err;
    }
    *out_db = db;
    return ERR_OK;
}

void db_close(DbContext **db) {
    if (db == NULL || *db == NULL) {
        return;
    }
    DbContext *ctx = *db;
    sqlite3_finalize(ctx->insert_message);
    sqlite3_finalize(ctx->load_recent);
    sqlite3_close(ctx->handle);  // NULL-safe.
    free(ctx);
    *db = NULL;
}

ErrCode db_begin(DbContext *db) {
    return (db == NULL) ? ERR_INVALID_ARG : db_exec(db, "BEGIN;");
}

ErrCode db_commit(DbContext *db) {
    return (db == NULL) ? ERR_INVALID_ARG : db_exec(db, "COMMIT;");
}

static bool db_slice_fits_int(StrSlice s) {
    return s.len <= (size_t)INT32_MAX;
}

ErrCode db_insert_message(DbContext *db, const DbMessage *msg) {
    if (db == NULL || msg == NULL || !db_slice_fits_int(msg->author) || !db_slice_fits_int(msg->body)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db->insert_message;
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    // SQLITE_TRANSIENT: SQLite copies the text, so the caller's buffers need
    // not outlive this call.
    int rc = sqlite3_bind_int(stmt, 1, msg->is_outgoing ? 1 : 0);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 2, msg->author.ptr, (int)msg->author.len, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 3, msg->body.ptr, (int)msg->body.len, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, msg->sent_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, msg->received_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    sqlite3_reset(stmt);
    if (rc != SQLITE_DONE) {
        LOG_ERROR("insert message failed: %s", sqlite3_errmsg(db->handle));
        return ERR_DB;
    }
    return ERR_OK;
}

static StrSlice db_column_text(sqlite3_stmt *stmt, int column) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    int bytes = sqlite3_column_bytes(stmt, column);
    if (text == NULL || bytes < 0) {
        return str_make("", 0);
    }
    return str_make((const char *)text, (size_t)bytes);
}

ErrCode db_load_recent_messages(DbContext *db, uint32_t limit, DbMessageVisitor visit,
                                void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db->load_recent;
    sqlite3_reset(stmt);
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)limit) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbMessage msg = {0};
        msg.is_outgoing = sqlite3_column_int(stmt, 0) != 0;
        msg.author = db_column_text(stmt, 1);
        msg.body = db_column_text(stmt, 2);
        msg.sent_at_ms = sqlite3_column_int64(stmt, 3);
        msg.received_at_ms = sqlite3_column_int64(stmt, 4);
        // The file is outside our control: re-validate before display.
        if (!utf8_is_valid(msg.author.ptr, msg.author.len) || !utf8_is_valid(msg.body.ptr, msg.body.len)) {
            LOG_WARN("skipping stored message with invalid UTF-8");
            continue;
        }
        visit(&msg, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}
