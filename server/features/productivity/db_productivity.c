#include "features/productivity/db_productivity.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_PRODUCTIVITY_SQL[] = {
    {SDB_STMT_COUNT_PINS,
     "SELECT COUNT(*) FROM pins WHERE channel_id = ?1;"},
    {SDB_STMT_INSERT_PIN,
     "INSERT INTO pins (channel_id, message_id, pinned_by, pinned_at_ms) VALUES (?1, ?2, ?3, ?4)"
     " ON CONFLICT (channel_id, message_id) DO NOTHING;"},
    {SDB_STMT_DELETE_PIN,
     "DELETE FROM pins WHERE channel_id = ?1 AND message_id = ?2;"},
    {SDB_STMT_PINS_AFTER,
     "SELECT message_id, pinned_by, pinned_at_ms FROM pins WHERE channel_id = ?1 AND message_id > ?2"
     " ORDER BY message_id LIMIT ?3;"},
    {SDB_STMT_SET_READ_CURSOR,
     "INSERT INTO read_cursors (channel_id, user_id, last_read_id, read_at_ms, shared)"
     " VALUES (?1, ?2, ?3, ?4, ?5) ON CONFLICT (channel_id, user_id) DO UPDATE SET"
     " last_read_id = excluded.last_read_id, read_at_ms = excluded.read_at_ms, shared = excluded.shared;"},
    {SDB_STMT_READ_CURSORS_AFTER,
     "SELECT user_id, last_read_id, read_at_ms, shared FROM read_cursors WHERE channel_id = ?1"
     " AND user_id > ?2 AND (user_id = ?3 OR shared = 1) ORDER BY user_id LIMIT ?4;"},
    {SDB_STMT_DELETE_MEMBER_CURSOR,
     "DELETE FROM read_cursors WHERE channel_id = ?1 AND user_id = ?2;"},
    {SDB_STMT_COUNT_USER_SCHEDULED,
     "SELECT COUNT(*) FROM scheduled_messages WHERE user_id = ?1;"},
    {SDB_STMT_INSERT_SCHEDULED,
     "INSERT INTO scheduled_messages"
     " (user_id, channel_id, deliver_at_ms, created_at_ms, parent_id, broadcast_to_channel,"
     "  has_blob, blob_sha, blob_size, ciphertext)"
     " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10);"},
    {SDB_STMT_DELETE_SCHEDULED_OWN,
     "DELETE FROM scheduled_messages WHERE id = ?1 AND user_id = ?2;"},
    {SDB_STMT_DELETE_SCHEDULED_BY_ID,
     "DELETE FROM scheduled_messages WHERE id = ?1;"},
    {SDB_STMT_LIST_USER_SCHEDULED,
     "SELECT id, channel_id, deliver_at_ms, created_at_ms, parent_id, broadcast_to_channel,"
     " has_blob, blob_sha, blob_size FROM scheduled_messages"
     " WHERE user_id = ?1 ORDER BY deliver_at_ms, id LIMIT ?2;"},
    {SDB_STMT_NEXT_SCHEDULED_DUE,
     "SELECT COALESCE(MIN(deliver_at_ms), 0) FROM scheduled_messages;"},
    {SDB_STMT_NEXT_DUE_SCHEDULED,
     "SELECT id, user_id, channel_id, deliver_at_ms, created_at_ms, parent_id,"
     " broadcast_to_channel, has_blob, blob_sha, blob_size, ciphertext"
     " FROM scheduled_messages WHERE deliver_at_ms <= ?1 ORDER BY deliver_at_ms, id LIMIT 1;"},
    {SDB_STMT_GET_USER_BOOKMARKS,
     "SELECT version, updated_at_ms, blob FROM user_bookmarks WHERE user_id = ?1;"},
    {SDB_STMT_SET_USER_BOOKMARKS,
     "INSERT INTO user_bookmarks (user_id, version, updated_at_ms, blob)"
     " VALUES (?1, ?2, ?3, ?4)"
     " ON CONFLICT (user_id) DO UPDATE SET"
     " version = excluded.version, updated_at_ms = excluded.updated_at_ms, blob = excluded.blob;"},
};

const SdbStmtTable SDB_TABLE_PRODUCTIVITY = {SDB_PRODUCTIVITY_SQL, sizeof(SDB_PRODUCTIVITY_SQL) / sizeof(SDB_PRODUCTIVITY_SQL[0])};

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

static bool sdb_read_scheduled_blob_cols(sqlite3_stmt *stmt, int has_col, int sha_col, int size_col,
                                         SdbScheduledMeta *meta) {
    meta->has_blob = sqlite3_column_int(stmt, has_col) != 0;
    if (!meta->has_blob) {
        return true;
    }
    int sha_len = sqlite3_column_bytes(stmt, sha_col);
    const void *sha = sqlite3_column_blob(stmt, sha_col);
    sqlite3_int64 bsize = sqlite3_column_int64(stmt, size_col);
    if (sha == NULL || sha_len != (int)ATTACH_SHA256_BYTES || bsize <= 0 ||
        (uint64_t)bsize > ATTACH_MAX_BYTES) {
        return false;
    }
    memcpy(meta->blob_sha256, sha, ATTACH_SHA256_BYTES);
    meta->blob_size = (uint64_t)bsize;
    return true;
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

ErrCode sdb_count_user_scheduled(ServerDb *db, uint64_t user_id, uint32_t *out_count) {
    if (db == NULL || out_count == NULL || user_id == 0 || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_COUNT_USER_SCHEDULED);
    ErrCode err = ERR_DB;
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id) == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW) {
        sqlite3_int64 n = sqlite3_column_int64(stmt, 0);
        *out_count = (n <= 0) ? 0u : (n > (sqlite3_int64)UINT32_MAX ? UINT32_MAX : (uint32_t)n);
        err = ERR_OK;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_insert_scheduled(ServerDb *db, const SdbScheduledMeta *meta, ByteSlice ciphertext,
                             uint64_t *out_id) {
    if (db == NULL || meta == NULL || out_id == NULL || meta->user_id == 0 || meta->channel_id == 0 ||
        !sdb_id_fits(meta->user_id) || !sdb_id_fits(meta->channel_id) || !sdb_id_fits(meta->parent_id) ||
        meta->deliver_at_ms <= 0 || meta->created_at_ms < 0 ||
        (meta->broadcast_to_channel && meta->parent_id == 0) ||
        ciphertext.ptr == NULL || ciphertext.len == 0 || ciphertext.len > SDB_MAX_E2EE_BYTES ||
        (meta->has_blob && (meta->blob_size == 0 || meta->blob_size > ATTACH_MAX_BYTES))) {
        return ERR_INVALID_ARG;
    }
    *out_id = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_SCHEDULED);
    int rc = sdb_bind_pair(stmt, meta->user_id, meta->channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, meta->deliver_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, meta->created_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)meta->parent_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 6, meta->broadcast_to_channel ? 1 : 0);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 7, meta->has_blob ? 1 : 0);
    }
    if (rc == SQLITE_OK) {
        rc = meta->has_blob
                 ? sqlite3_bind_blob(stmt, 8, meta->blob_sha256, (int)ATTACH_SHA256_BYTES, SQLITE_STATIC)
                 : sqlite3_bind_null(stmt, 8);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 9, (sqlite3_int64)meta->blob_size);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 10, ciphertext.ptr, (int)ciphertext.len, SQLITE_STATIC);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_delete_scheduled_own(ServerDb *db, uint64_t scheduled_id, uint64_t user_id, bool *out_deleted) {
    if (db == NULL || out_deleted == NULL || scheduled_id == 0 || user_id == 0 ||
        !sdb_id_fits(scheduled_id) || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_deleted = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_SCHEDULED_OWN);
    ErrCode err = sdb_step_write(db, stmt, sdb_bind_pair(stmt, scheduled_id, user_id), NULL);
    *out_deleted = (err == ERR_OK) && sqlite3_changes(db->handle) == 1;
    return err;
}

ErrCode sdb_delete_scheduled_by_id(ServerDb *db, uint64_t scheduled_id) {
    if (db == NULL || scheduled_id == 0 || !sdb_id_fits(scheduled_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_SCHEDULED_BY_ID);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)scheduled_id);
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_list_user_scheduled(ServerDb *db, uint64_t user_id, SdbScheduledMeta *out, uint32_t cap,
                                uint32_t *out_count) {
    if (db == NULL || out == NULL || out_count == NULL || cap == 0 || user_id == 0 ||
        !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LIST_USER_SCHEDULED);
    int rc = sdb_bind_pair(stmt, user_id, (uint64_t)cap);
    if (rc != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    uint32_t n = 0;
    while (n < cap && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbScheduledMeta m = {0};
        m.id = sdb_column_id(stmt, 0);
        m.user_id = user_id;
        m.channel_id = sdb_column_id(stmt, 1);
        m.deliver_at_ms = sqlite3_column_int64(stmt, 2);
        m.created_at_ms = sqlite3_column_int64(stmt, 3);
        m.parent_id = sdb_column_id(stmt, 4);
        m.broadcast_to_channel = sqlite3_column_int(stmt, 5) != 0;
        if (m.id != 0 && m.channel_id != 0 && m.deliver_at_ms > 0 && m.created_at_ms >= 0 &&
            sdb_read_scheduled_blob_cols(stmt, 6, 7, 8, &m)) {
            out[n++] = m;
        }
    }
    ErrCode err = (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
    sqlite3_reset(stmt);
    *out_count = n;
    return err;
}

ErrCode sdb_next_scheduled_due_ms(ServerDb *db, int64_t *out_due_ms) {
    if (db == NULL || out_due_ms == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_due_ms = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_NEXT_SCHEDULED_DUE);
    ErrCode err = ERR_DB;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        sqlite3_int64 v = sqlite3_column_int64(stmt, 0);
        *out_due_ms = (v > 0) ? v : 0;
        err = ERR_OK;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_next_due_scheduled(ServerDb *db, int64_t now_ms, SdbScheduledMeta *out_meta, uint8_t *out_ct,
                               size_t ct_cap, bool *out_found) {
    if (db == NULL || out_meta == NULL || out_ct == NULL || out_found == NULL ||
        ct_cap < SDB_MAX_E2EE_BYTES || now_ms < 0) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    memset(out_meta, 0, sizeof(*out_meta));
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_NEXT_DUE_SCHEDULED);
    int rc = sqlite3_bind_int64(stmt, 1, now_ms);
    if (rc != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        SdbScheduledMeta m = {0};
        m.id = sdb_column_id(stmt, 0);
        m.user_id = sdb_column_id(stmt, 1);
        m.channel_id = sdb_column_id(stmt, 2);
        m.deliver_at_ms = sqlite3_column_int64(stmt, 3);
        m.created_at_ms = sqlite3_column_int64(stmt, 4);
        m.parent_id = sdb_column_id(stmt, 5);
        m.broadcast_to_channel = sqlite3_column_int(stmt, 6) != 0;
        int ct_len = sqlite3_column_bytes(stmt, 10);
        const void *ct = sqlite3_column_blob(stmt, 10);
        if (m.id != 0 && m.user_id != 0 && m.channel_id != 0 && m.deliver_at_ms > 0 &&
            m.created_at_ms >= 0 && ct != NULL && ct_len >= 1 && (size_t)ct_len <= SDB_MAX_E2EE_BYTES &&
            sdb_read_scheduled_blob_cols(stmt, 7, 8, 9, &m)) {
            memcpy(out_ct, ct, (size_t)ct_len);
            m.ciphertext_len = (size_t)ct_len;
            *out_meta = m;
            *out_found = true;
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_get_user_bookmarks(ServerDb *db, uint64_t user_id, uint64_t *out_version,
                               int64_t *out_updated_at_ms, uint8_t *out_blob, size_t blob_cap,
                               size_t *out_len, bool *out_found) {
    if (db == NULL || out_version == NULL || out_updated_at_ms == NULL || out_blob == NULL ||
        out_len == NULL || out_found == NULL || user_id == 0 || !sdb_id_fits(user_id) ||
        blob_cap < SDB_MAX_BOOKMARK_BLOB_BYTES) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    *out_version = 0;
    *out_updated_at_ms = 0;
    *out_len = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_GET_USER_BOOKMARKS);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        uint64_t ver = sdb_column_id(stmt, 0);
        int64_t updated = sqlite3_column_int64(stmt, 1);
        int blen = sqlite3_column_bytes(stmt, 2);
        const void *blob = sqlite3_column_blob(stmt, 2);
        if (ver != 0 && updated >= 0 && blob != NULL && blen >= 1 &&
            (size_t)blen <= SDB_MAX_BOOKMARK_BLOB_BYTES) {
            memcpy(out_blob, blob, (size_t)blen);
            *out_version = ver;
            *out_updated_at_ms = updated;
            *out_len = (size_t)blen;
            *out_found = true;
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_set_user_bookmarks(ServerDb *db, uint64_t user_id, uint64_t version, int64_t updated_at_ms,
                               ByteSlice blob) {
    if (db == NULL || user_id == 0 || !sdb_id_fits(user_id) || version == 0 || !sdb_id_fits(version) ||
        updated_at_ms < 0 || blob.ptr == NULL || blob.len == 0 || blob.len > SDB_MAX_BOOKMARK_BLOB_BYTES) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_USER_BOOKMARKS);
    int rc = sdb_bind_pair(stmt, user_id, version);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, updated_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 4, blob.ptr, (int)blob.len, SQLITE_STATIC);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}
