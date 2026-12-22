#include "features/channels/db_channels.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_CHANNELS_SQL[] = {
    {SDB_STMT_LOAD_CHANNELS,
     "SELECT id, name, dm_user_lo, dm_user_hi, created_by, kind, visibility, topic, description,"
     " archived_at_ms IS NOT NULL, deleted_at_ms IS NOT NULL, member_epoch, created_at_ms"
     " FROM channels ORDER BY id;"},
    {SDB_STMT_LOAD_MEMBERS,
     "SELECT channel_id, user_id FROM channel_members;"},
    {SDB_STMT_INSERT_CHANNEL,
     "INSERT INTO channels (name, created_by, created_at_ms, visibility) VALUES (?1, ?2, ?3, ?4);"},
    {SDB_STMT_INSERT_DM_CHANNEL,
     "INSERT INTO channels (name, created_by, created_at_ms, dm_user_lo, dm_user_hi, kind) "
     "VALUES (?1, ?2, ?3, ?4, ?5, 1);"},
    {SDB_STMT_INSERT_MEMBER,
     "INSERT OR IGNORE INTO channel_members (channel_id, user_id, joined_at_ms) "
     "VALUES (?1, ?2, ?3);"},
    {SDB_STMT_DELETE_MEMBER,
     "DELETE FROM channel_members WHERE channel_id = ?1 AND user_id = ?2;"},
    {SDB_STMT_DELETE_MEMBER_SENDER_KEYS,
     "DELETE FROM sender_key_dist WHERE channel_id = ?1 AND (sender_id = ?2 OR recipient_id = ?2);"},
    {SDB_STMT_PUT_SENDER_KEY,
     "INSERT OR REPLACE INTO sender_key_dist"
     " (channel_id, sender_id, recipient_id, epoch, ciphertext, created_at_ms)"
     " VALUES (?1, ?2, ?3, ?4, ?5, ?6);"},
    {SDB_STMT_PRUNE_SENDER_KEYS,
     "DELETE FROM sender_key_dist WHERE channel_id = ?1 AND sender_id = ?2 AND recipient_id = ?3"
     " AND id NOT IN (SELECT id FROM sender_key_dist WHERE channel_id = ?1 AND sender_id = ?2"
     " AND recipient_id = ?3 ORDER BY id DESC LIMIT ?4);"},
    {SDB_STMT_NEXT_SENDER_KEY,
     "SELECT id, channel_id, sender_id, epoch, ciphertext FROM sender_key_dist"
     " WHERE recipient_id = ?1 AND id > ?2 ORDER BY id LIMIT 1;"},
    {SDB_STMT_INSERT_GROUP_DM,
     "INSERT INTO channels (name, created_by, created_at_ms, kind, visibility) VALUES (?1, ?2, ?3, 2, 1);"},
    {SDB_STMT_SET_CHANNEL_NAME,
     "UPDATE channels SET name = ?2 WHERE id = ?1;"},
    {SDB_STMT_SET_CHANNEL_TOPIC,
     "UPDATE channels SET topic = ?2 WHERE id = ?1;"},
    {SDB_STMT_SET_CHANNEL_DESCRIPTION,
     "UPDATE channels SET description = ?2 WHERE id = ?1;"},
    {SDB_STMT_SET_CHANNEL_VISIBILITY,
     "UPDATE channels SET visibility = ?2 WHERE id = ?1;"},
    {SDB_STMT_SET_CHANNEL_ARCHIVED,
     "UPDATE channels SET archived_at_ms = ?2 WHERE id = ?1;"},
    {SDB_STMT_CONVERT_GROUP_DM,
     "UPDATE channels SET kind = 0, visibility = 1, name = ?2, created_by = ?3 WHERE id = ?1 AND kind = 2;"},
    {SDB_STMT_MARK_CHANNEL_DELETED,
     "UPDATE channels SET deleted_at_ms = ?2, name = ?3 WHERE id = ?1;"},
    {SDB_STMT_DELETE_CHANNEL_MEMBERS,
     "DELETE FROM channel_members WHERE channel_id = ?1;"},
    {SDB_STMT_DELETE_CHANNEL_PINS,
     "DELETE FROM pins WHERE channel_id = ?1;"},
    {SDB_STMT_DELETE_CHANNEL_CURSORS,
     "DELETE FROM read_cursors WHERE channel_id = ?1;"},
    {SDB_STMT_DELETE_CHANNEL_SENDER_KEYS,
     "DELETE FROM sender_key_dist WHERE channel_id = ?1;"},
    {SDB_STMT_DELETE_CHANNEL_DOCS,
     "DELETE FROM docs WHERE channel_id = ?1;"},
    {SDB_STMT_DELETE_CHANNEL_DOC_OPS,
     "DELETE FROM doc_ops WHERE channel_id = ?1;"},
    {SDB_STMT_BUMP_MEMBER_EPOCH,
     "UPDATE channels SET member_epoch = member_epoch + 1 WHERE id = ?1;"},
};

const SdbStmtTable SDB_TABLE_CHANNELS = {SDB_CHANNELS_SQL, sizeof(SDB_CHANNELS_SQL) / sizeof(SDB_CHANNELS_SQL[0])};

static ErrCode sdb_insert_dm_row(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, int64_t now_ms,
                                 uint64_t *out_id) {
    char name[64];
    int n = snprintf(name, sizeof(name), "@dm-%llu-%llu", (unsigned long long)lo, (unsigned long long)hi);
    if (n <= 0 || (size_t)n >= sizeof(name)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_DM_CHANNEL);
    int rc = sqlite3_bind_text(stmt, 1, name, n, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)lo);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)hi);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

static ErrCode sdb_delete_member_rows(ServerDb *db, uint64_t channel_id, uint64_t user_id) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_MEMBER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_DELETE_MEMBER_SENDER_KEYS);
    rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static int sdb_bind_sender_key_route(sqlite3_stmt *stmt, uint64_t channel_id, uint64_t sender_id,
                                     uint64_t recipient_id) {
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)sender_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)recipient_id);
    }
    return rc;
}

static bool sdb_read_sender_key(sqlite3_stmt *stmt, SdbSenderKey *out) {
    memset(out, 0, sizeof(*out));
    out->row_id = sdb_column_id(stmt, 0);
    out->channel_id = sdb_column_id(stmt, 1);
    out->sender_id = sdb_column_id(stmt, 2);
    sqlite3_int64 epoch = sqlite3_column_int64(stmt, 3);
    const void *blob = sqlite3_column_blob(stmt, 4);
    int len = sqlite3_column_bytes(stmt, 4);
    if (out->row_id == 0 || out->channel_id == 0 || out->sender_id == 0 || epoch <= 0 ||
        epoch > (sqlite3_int64)UINT32_MAX || blob == NULL || len <= 0 ||
        (size_t)len > SDB_MAX_SENDER_KEY_BYTES) {
        return false;
    }
    out->epoch = (uint32_t)epoch;
    memcpy(out->ciphertext, blob, (size_t)len);
    out->ciphertext_len = (size_t)len;
    return true;
}

static ErrCode sdb_write_channel(ServerDb *db, SdbStmt which, uint64_t channel_id) {
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    return sdb_step_write(db, stmt, sdb_bind_id(stmt, 1, channel_id), NULL);
}

static ErrCode sdb_set_channel_text(ServerDb *db, SdbStmt which, uint64_t channel_id, StrSlice text) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id) || !sdb_text_fits(text)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 2, text);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static ErrCode sdb_insert_group_dm_row(ServerDb *db, StrSlice key_name, uint64_t creator_id, int64_t now_ms,
                                       uint64_t *out_id) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_GROUP_DM);
    int rc = sdb_bind_text(stmt, 1, key_name);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

static ErrCode sdb_mark_channel_deleted(ServerDb *db, uint64_t channel_id, int64_t now_ms) {
    char name[48];
    int n = snprintf(name, sizeof(name), "#deleted-%llu", (unsigned long long)channel_id);
    if (n <= 0 || (size_t)n >= sizeof(name)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MARK_CHANNEL_DELETED);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 3, name, n, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_load_channels(ServerDb *db, SdbChannelVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_CHANNELS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbChannel channel = {.id = sdb_column_id(stmt, 0), .name = sdb_column_text(stmt, 1),
                              .dm_user_ids = {sdb_column_id(stmt, 2), sdb_column_id(stmt, 3)},
                              .creator_id = sdb_column_id(stmt, 4)};
        sdb_read_channel_v15(stmt, &channel);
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

ErrCode sdb_insert_channel(ServerDb *db, StrSlice name, uint64_t creator_id, uint8_t visibility, int64_t now_ms,
                           uint64_t *out_id) {
    if (db == NULL || out_id == NULL || !sdb_text_fits(name) || !sdb_id_fits(creator_id) || visibility > 1u) {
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
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 4, (int)visibility);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_insert_dm_channel(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, int64_t now_ms,
                              uint64_t *out_id) {
    if (db == NULL || out_id == NULL || lo == 0 || lo > hi || !sdb_id_fits(hi) || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_exec(db, "BEGIN;");
    if (err != ERR_OK) {
        return err;
    }
    uint64_t id = 0;
    err = sdb_insert_dm_row(db, lo, hi, creator_id, now_ms, &id);
    if (err == ERR_OK) {
        err = sdb_insert_member(db, id, lo, now_ms);
    }
    if (err == ERR_OK && hi != lo) {
        err = sdb_insert_member(db, id, hi, now_ms);
    }
    if (err != ERR_OK) {
        sdb_exec(db, "ROLLBACK;");
        return err;
    }
    err = sdb_exec(db, "COMMIT;");
    if (err == ERR_OK) {
        *out_id = id;
    }
    return err;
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

ErrCode sdb_remove_member(ServerDb *db, uint64_t channel_id, uint64_t user_id) {
    if (db == NULL || channel_id == 0 || user_id == 0 || !sdb_id_fits(channel_id) || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_exec(db, "BEGIN;");
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_delete_member_rows(db, channel_id, user_id);
    if (err != ERR_OK) {
        sdb_exec(db, "ROLLBACK;");
        return err;
    }
    return sdb_exec(db, "COMMIT;");
}

ErrCode sdb_put_sender_key(ServerDb *db, uint64_t channel_id, uint64_t sender_id, uint64_t recipient_id,
                           uint32_t epoch, ByteSlice ciphertext, int64_t now_ms, uint32_t keep_epochs) {
    bool ids_ok = sdb_id_fits(channel_id) && sdb_id_fits(sender_id) && sdb_id_fits(recipient_id);
    if (db == NULL || !ids_ok || channel_id == 0 || sender_id == 0 || recipient_id == 0 || epoch == 0 ||
        ciphertext.ptr == NULL || ciphertext.len == 0 || ciphertext.len > SDB_MAX_SENDER_KEY_BYTES ||
        keep_epochs == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_PUT_SENDER_KEY);
    int rc = sdb_bind_sender_key_route(stmt, channel_id, sender_id, recipient_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)epoch);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 5, ciphertext.ptr, (int)ciphertext.len, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 6, now_ms);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_PRUNE_SENDER_KEYS);
    rc = sdb_bind_sender_key_route(stmt, channel_id, sender_id, recipient_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)keep_epochs);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_next_sender_key(ServerDb *db, uint64_t recipient_id, uint64_t after_row_id, bool *out_found,
                            SdbSenderKey *out_key) {
    if (db == NULL || out_found == NULL || out_key == NULL || !sdb_id_fits(recipient_id) ||
        !sdb_id_fits(after_row_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    uint64_t cursor = after_row_id;
    for (;;) {
        sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_NEXT_SENDER_KEY);
        int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)recipient_id);
        if (rc == SQLITE_OK) {
            rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)cursor);
        }
        rc = (rc == SQLITE_OK) ? sqlite3_step(stmt) : rc;
        if (rc == SQLITE_DONE) {
            sqlite3_reset(stmt);
            return ERR_OK;
        }
        if (rc != SQLITE_ROW) {
            sqlite3_reset(stmt);
            return ERR_DB;
        }
        bool is_valid = sdb_read_sender_key(stmt, out_key);
        uint64_t row_id = sdb_column_id(stmt, 0);
        sqlite3_reset(stmt);
        if (is_valid) {
            *out_found = true;
            return ERR_OK;
        }
        LOG_WARN("skipping malformed sender key row %llu", (unsigned long long)row_id);
        if (row_id <= cursor) {
            return ERR_DB;
        }
        cursor = row_id;
    }
}

void sdb_read_channel_v15(sqlite3_stmt *stmt, SdbChannel *channel) {
    channel->kind = (uint8_t)(sqlite3_column_int(stmt, 5) & 0xFF);
    channel->visibility = (uint8_t)(sqlite3_column_int(stmt, 6) & 0xFF);
    channel->topic = sdb_column_text(stmt, 7);
    channel->description = sdb_column_text(stmt, 8);
    channel->is_archived = sqlite3_column_int(stmt, 9) != 0;
    channel->is_deleted = sqlite3_column_int(stmt, 10) != 0;
    sqlite3_int64 epoch = sqlite3_column_int64(stmt, 11);
    channel->member_epoch = (epoch > 0 && epoch <= (sqlite3_int64)UINT32_MAX) ? (uint32_t)epoch : 0u;
    sqlite3_int64 created = sqlite3_column_int64(stmt, 12);
    channel->created_at_ms = (created > 0) ? (int64_t)created : 0;
}

ErrCode sdb_insert_group_dm(ServerDb *db, StrSlice key_name, uint64_t creator_id, int64_t now_ms,
                            const uint64_t *member_ids, size_t count, uint64_t *out_id) {
    if (db == NULL || out_id == NULL || member_ids == NULL || count == 0 || !sdb_text_fits(key_name) ||
        creator_id == 0 || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t id = 0;
    err = sdb_insert_group_dm_row(db, key_name, creator_id, now_ms, &id);
    for (size_t i = 0; err == ERR_OK && i < count; i++) {
        err = sdb_insert_member(db, id, member_ids[i], now_ms);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
        return err;
    }
    *out_id = id;
    return ERR_OK;
}

ErrCode sdb_set_channel_name(ServerDb *db, uint64_t channel_id, StrSlice name) {
    return sdb_set_channel_text(db, SDB_STMT_SET_CHANNEL_NAME, channel_id, name);
}

ErrCode sdb_set_channel_topic(ServerDb *db, uint64_t channel_id, StrSlice topic) {
    return sdb_set_channel_text(db, SDB_STMT_SET_CHANNEL_TOPIC, channel_id, topic);
}

ErrCode sdb_set_channel_description(ServerDb *db, uint64_t channel_id, StrSlice description) {
    return sdb_set_channel_text(db, SDB_STMT_SET_CHANNEL_DESCRIPTION, channel_id, description);
}

ErrCode sdb_set_channel_visibility(ServerDb *db, uint64_t channel_id, uint8_t visibility) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id) || visibility > 1u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_CHANNEL_VISIBILITY);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 2, (int)visibility);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_set_channel_archived(ServerDb *db, uint64_t channel_id, int64_t archived_at_ms) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id) || archived_at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_CHANNEL_ARCHIVED);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = (archived_at_ms == 0) ? sqlite3_bind_null(stmt, 2) : sqlite3_bind_int64(stmt, 2, archived_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_convert_group_dm(ServerDb *db, uint64_t channel_id, StrSlice name, uint64_t creator_id) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id) || !sdb_text_fits(name) ||
        creator_id == 0 || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_CONVERT_GROUP_DM);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 2, name);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 3, creator_id);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_channel(ServerDb *db, uint64_t channel_id, int64_t now_ms) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    static const SdbStmt CLEANUP[] = {
        SDB_STMT_DELETE_CHANNEL_MEMBERS, SDB_STMT_DELETE_CHANNEL_PINS, SDB_STMT_DELETE_CHANNEL_CURSORS,
        SDB_STMT_DELETE_CHANNEL_SENDER_KEYS, SDB_STMT_DELETE_CHANNEL_DOCS, SDB_STMT_DELETE_CHANNEL_DOC_OPS,
    };
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_mark_channel_deleted(db, channel_id, now_ms);
    for (size_t i = 0; err == ERR_OK && i < sizeof(CLEANUP) / sizeof(CLEANUP[0]); i++) {
        err = sdb_write_channel(db, CLEANUP[i], channel_id);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
    }
    return err;
}

ErrCode sdb_bump_member_epoch(ServerDb *db, uint64_t channel_id) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    return sdb_write_channel(db, SDB_STMT_BUMP_MEMBER_EPOCH, channel_id);
}
