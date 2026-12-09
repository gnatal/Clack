// Pinned messages and exact read cursors (Part 14A). Parameterized
// statements only; rows read back are validated before they are used.

#include "db/db_internal.h"

static ErrCode db_bind_key(sqlite3_stmt *stmt, uint64_t channel_id, uint64_t message_id) {
    ErrCode err = db_bind_id(stmt, 1, channel_id);
    return (err == ERR_OK) ? db_bind_id(stmt, 2, message_id) : err;
}

ErrCode db_set_pin(DbContext *db, const DbPin *pin, bool is_pinned) {
    if (db == NULL || pin == NULL || pin->channel_id == 0 || pin->message_id == 0 || pin->pinned_at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    if (!is_pinned) {
        sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_PIN);
        return db_step_write(db, stmt, db_bind_key(stmt, pin->channel_id, pin->message_id), NULL);
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_UPSERT_PIN);
    ErrCode err = db_bind_key(stmt, pin->channel_id, pin->message_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 3, pin->pinned_by);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 4, pin->pinned_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_clear_pins(DbContext *db) {
    if (db == NULL) {
        return ERR_INVALID_ARG;
    }
    return db_step_write(db, db_stmt(db, DB_STMT_CLEAR_PINS), ERR_OK, NULL);
}

ErrCode db_load_pins(DbContext *db, DbPinVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_PINS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbPin pin = {
            .channel_id = db_column_id(stmt, 0),
            .message_id = db_column_id(stmt, 1),
            .pinned_by = db_column_id(stmt, 2),
            .pinned_at_ms = sqlite3_column_int64(stmt, 3),
        };
        if (pin.channel_id != 0 && pin.message_id != 0 && pin.pinned_at_ms >= 0) {
            visit(&pin, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_load_pinned_messages(DbContext *db, uint64_t channel_id, uint32_t limit, DbMessageVisitor visit,
                                void *userdata) {
    if (db == NULL || visit == NULL || channel_id == 0 || limit == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_PINNED_MESSAGES);
    ErrCode err = db_bind_id(stmt, 1, channel_id);
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 2, (sqlite3_int64)limit) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err != ERR_OK) {
        return err;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        db_visit_message_row(stmt, channel_id, visit, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_set_read_cursor(DbContext *db, uint64_t channel_id, uint64_t last_read_id) {
    if (db == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SET_READ_CURSOR);
    return db_step_write(db, stmt, db_bind_key(stmt, channel_id, last_read_id), NULL);
}

ErrCode db_count_unread(DbContext *db, uint64_t channel_id, uint64_t last_read_id, uint64_t self_user_id,
                        uint32_t *out_count) {
    if (db == NULL || out_count == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_COUNT_UNREAD);
    ErrCode err = db_bind_key(stmt, channel_id, last_read_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 3, self_user_id);
    }
    if (err != ERR_OK) {
        return err;
    }
    err = ERR_DB;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        sqlite3_int64 n = sqlite3_column_int64(stmt, 0);
        *out_count = (n <= 0) ? 0u : (n > (sqlite3_int64)UINT32_MAX ? UINT32_MAX : (uint32_t)n);
        err = ERR_OK;
    }
    sqlite3_reset(stmt);
    return err;
}
