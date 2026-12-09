// Channel pins and read cursors (Part 14A, protocol v13).
// Every query is a prepared statement with bound parameters. Rows read back
// are validated like any stored input before they reach the wire.

#include "server_db_internal.h"

static int sdb_bind_pair(sqlite3_stmt *stmt, uint64_t first, uint64_t second) {
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)first);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)second);
    }
    return rc;
}

ErrCode sdb_count_pins(ServerDb *db, uint64_t channel_id, uint32_t *out_count) {
    if (db == NULL || out_count == NULL || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_COUNT_PINS);
    ErrCode err = ERR_DB;
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id) == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW) {
        sqlite3_int64 n = sqlite3_column_int64(stmt, 0);
        *out_count = (n <= 0) ? 0u : (n > (sqlite3_int64)UINT32_MAX ? UINT32_MAX : (uint32_t)n);
        err = ERR_OK;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_add_pin(ServerDb *db, const SdbPin *pin, bool *out_added) {
    if (db == NULL || pin == NULL || out_added == NULL || pin->channel_id == 0 || pin->message_id == 0 ||
        !sdb_id_fits(pin->channel_id) || !sdb_id_fits(pin->message_id) || !sdb_id_fits(pin->pinned_by) ||
        pin->pinned_at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    *out_added = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_PIN);
    int rc = sdb_bind_pair(stmt, pin->channel_id, pin->message_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)pin->pinned_by);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, pin->pinned_at_ms);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    *out_added = (err == ERR_OK) && sqlite3_changes(db->handle) == 1;
    return err;
}

ErrCode sdb_remove_pin(ServerDb *db, uint64_t channel_id, uint64_t message_id, bool *out_removed) {
    if (db == NULL || out_removed == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(message_id)) {
        return ERR_INVALID_ARG;
    }
    *out_removed = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_PIN);
    ErrCode err = sdb_step_write(db, stmt, sdb_bind_pair(stmt, channel_id, message_id), NULL);
    *out_removed = (err == ERR_OK) && sqlite3_changes(db->handle) == 1;
    return err;
}

ErrCode sdb_list_pins(ServerDb *db, uint64_t channel_id, uint64_t after_message_id, SdbPin *out,
                      uint32_t cap, uint32_t *out_count) {
    if (db == NULL || out == NULL || out_count == NULL || cap == 0 || !sdb_id_fits(channel_id) ||
        !sdb_id_fits(after_message_id)) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_PINS_AFTER);
    int rc = sdb_bind_pair(stmt, channel_id, after_message_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)cap);
    }
    if (rc != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    uint32_t n = 0;
    while (n < cap && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbPin pin = {0};
        pin.channel_id = channel_id;
        pin.message_id = sdb_column_id(stmt, 0);
        pin.pinned_by = sdb_column_id(stmt, 1);
        pin.pinned_at_ms = sqlite3_column_int64(stmt, 2);
        if (pin.message_id != 0 && pin.pinned_by != 0 && pin.pinned_at_ms >= 0) {
            out[n++] = pin;
        }
    }
    ErrCode err = (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
    sqlite3_reset(stmt);
    *out_count = n;
    return err;
}

ErrCode sdb_set_read_cursor(ServerDb *db, const SdbReadCursor *cursor) {
    if (db == NULL || cursor == NULL || cursor->channel_id == 0 || cursor->user_id == 0 ||
        !sdb_id_fits(cursor->channel_id) || !sdb_id_fits(cursor->user_id) ||
        !sdb_id_fits(cursor->last_read_id) || cursor->read_at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_READ_CURSOR);
    int rc = sdb_bind_pair(stmt, cursor->channel_id, cursor->user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)cursor->last_read_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, cursor->read_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 5, cursor->is_shared ? 1 : 0);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static int sdb_bind_cursor_query(sqlite3_stmt *stmt, uint64_t channel_id, uint64_t viewer_id,
                                 uint64_t after_user_id, uint32_t cap) {
    int rc = sdb_bind_pair(stmt, channel_id, after_user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)viewer_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)cap);
    }
    return rc;
}

ErrCode sdb_list_read_cursors(ServerDb *db, uint64_t channel_id, uint64_t viewer_id, uint64_t after_user_id,
                              SdbReadCursor *out, uint32_t cap, uint32_t *out_count) {
    if (db == NULL || out == NULL || out_count == NULL || cap == 0 || !sdb_id_fits(channel_id) ||
        !sdb_id_fits(viewer_id) || !sdb_id_fits(after_user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_READ_CURSORS_AFTER);
    int rc = sdb_bind_cursor_query(stmt, channel_id, viewer_id, after_user_id, cap);
    if (rc != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    uint32_t n = 0;
    while (n < cap && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbReadCursor c = {0};
        c.channel_id = channel_id;
        c.user_id = sdb_column_id(stmt, 0);
        c.last_read_id = sdb_column_id(stmt, 1);
        c.read_at_ms = sqlite3_column_int64(stmt, 2);
        c.is_shared = sqlite3_column_int(stmt, 3) != 0;
        if (c.user_id != 0 && c.read_at_ms >= 0) {
            out[n++] = c;
        }
    }
    ErrCode err = (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
    sqlite3_reset(stmt);
    *out_count = n;
    return err;
}

ErrCode sdb_delete_member_cursor(ServerDb *db, uint64_t channel_id, uint64_t user_id) {
    if (db == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_MEMBER_CURSOR);
    return sdb_step_write(db, stmt, sdb_bind_pair(stmt, channel_id, user_id), NULL);
}
