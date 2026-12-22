#include "features/messaging/db_messages.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_MESSAGES_SQL[] = {
    {SDB_STMT_MESSAGES_AFTER,
     "SELECT id, author_id, body, sent_at_ms, att_sha, att_size, att_kind, att_width,"
     " att_height, att_duration_ms, att_name FROM messages "
     "WHERE channel_id = ?1 AND id > ?2 ORDER BY id LIMIT ?3;"},
    {SDB_STMT_MAX_MESSAGE_ID,
     "SELECT COALESCE(MAX(id), 0) FROM messages;"},
    {SDB_STMT_INSERT_MSG_META,
     "INSERT OR REPLACE INTO message_meta"
     " (message_id, channel_id, author_id, msg_kind, parent_id, target_message_id,"
     "  broadcast_to_channel, reply_count, last_reply_at_ms, edited_at_ms, deleted)"
     " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, 0, 0, 0, 0);"},
    {SDB_STMT_GET_MSG_META,
     "SELECT message_id, channel_id, author_id, msg_kind, parent_id, target_message_id,"
     " broadcast_to_channel, reply_count, last_reply_at_ms, edited_at_ms, deleted"
     " FROM message_meta WHERE message_id = ?1;"},
    {SDB_STMT_BUMP_THREAD_REPLY,
     "UPDATE message_meta SET reply_count = reply_count + 1,"
     " last_reply_at_ms = CASE WHEN ?2 > last_reply_at_ms THEN ?2 ELSE last_reply_at_ms END"
     " WHERE message_id = ?1;"},
    {SDB_STMT_MARK_MSG_EDITED,
     "UPDATE message_meta SET edited_at_ms = ?2 WHERE message_id = ?1 AND deleted = 0;"},
    {SDB_STMT_MARK_MSG_DELETED,
     "UPDATE message_meta SET deleted = 1 WHERE message_id = ?1;"},
    {SDB_STMT_DEC_THREAD_REPLY,
     "UPDATE message_meta SET reply_count = CASE WHEN reply_count > 0 THEN reply_count - 1 ELSE 0 END"
     " WHERE message_id = ?1;"},
    {SDB_STMT_RECORD_REDACTED,
     "SELECT 1 FROM message_meta m WHERE m.message_id = ?1 AND ("
     "  m.deleted = 1 OR"
     "  (m.msg_kind = 1 AND EXISTS ("
     "    SELECT 1 FROM message_meta t WHERE t.message_id = m.target_message_id AND t.deleted = 1"
     "  ))"
     ") LIMIT 1;"},
    {SDB_STMT_REDACT_MESSAGE,
     "INSERT INTO message_meta (message_id, channel_id, author_id, deleted) VALUES (?1, ?2, ?3, 1)"
     " ON CONFLICT (message_id) DO UPDATE SET deleted = 1;"},
};

const SdbStmtTable SDB_TABLE_MESSAGES = {SDB_MESSAGES_SQL, sizeof(SDB_MESSAGES_SQL) / sizeof(SDB_MESSAGES_SQL[0])};

static bool sdb_read_attachment(sqlite3_stmt *stmt, int first, Attachment *out) {
    const void *sha = sqlite3_column_blob(stmt, first);
    if (sha == NULL || sqlite3_column_bytes(stmt, first) != (int)ATTACH_SHA256_BYTES) {
        return false;
    }
    Attachment att = {0};
    memcpy(att.sha256, sha, ATTACH_SHA256_BYTES);
    att.size = sdb_column_u64(stmt, first + 1);
    uint64_t kind = sdb_column_u64(stmt, first + 2);
    uint64_t width = sdb_column_u64(stmt, first + 3);
    uint64_t height = sdb_column_u64(stmt, first + 4);
    uint64_t duration = sdb_column_u64(stmt, first + 5);
    if (kind > ATTACH_KIND_VIDEO || width > ATTACH_MAX_DIMENSION || height > ATTACH_MAX_DIMENSION ||
        duration > ATTACH_MAX_DURATION_MS) {
        return false;
    }
    att.kind = (AttachKind)kind;
    att.width = (uint16_t)width;
    att.height = (uint16_t)height;
    att.duration_ms = (uint32_t)duration;
    if (!attachment_set_name(&att, sdb_column_text(stmt, first + 6)) || !attachment_is_valid(&att)) {
        return false;
    }
    *out = att;
    return true;
}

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
        msg.has_attachment = sdb_read_attachment(stmt, 4, &msg.attachment);
        if (!visit(&msg, userdata)) {
            rc = SQLITE_DONE;
            break;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_max_message_id(ServerDb *db, uint64_t *out_id) {
    if (db == NULL || out_id == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MAX_MESSAGE_ID);
    int rc = sqlite3_step(stmt);
    *out_id = (rc == SQLITE_ROW) ? sdb_column_u64(stmt, 0) : 0u;
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW) ? ERR_OK : ERR_DB;
}

ErrCode sdb_record_message_meta(ServerDb *db, const SdbMessageMeta *meta) {
    if (db == NULL || meta == NULL || meta->message_id == 0 || meta->channel_id == 0 ||
        meta->author_id == 0 || !sdb_id_fits(meta->message_id) || !sdb_id_fits(meta->channel_id) ||
        !sdb_id_fits(meta->author_id) || !sdb_id_fits(meta->parent_id) ||
        !sdb_id_fits(meta->target_message_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_MSG_META);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)meta->message_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)meta->channel_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)meta->author_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 4, (int)meta->msg_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)meta->parent_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 6, (sqlite3_int64)meta->target_message_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 7, meta->broadcast_to_channel ? 1 : 0);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_get_message_meta(ServerDb *db, uint64_t message_id, bool *out_found,
                             SdbMessageMeta *out_meta) {
    if (db == NULL || out_found == NULL || out_meta == NULL || message_id == 0 ||
        !sdb_id_fits(message_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    memset(out_meta, 0, sizeof(*out_meta));
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_GET_MSG_META);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)message_id);
    rc = (rc == SQLITE_OK) ? sqlite3_step(stmt) : rc;
    if (rc == SQLITE_ROW) {
        out_meta->message_id = sdb_column_id(stmt, 0);
        out_meta->channel_id = sdb_column_id(stmt, 1);
        out_meta->author_id = sdb_column_id(stmt, 2);
        int kind = sqlite3_column_int(stmt, 3);
        out_meta->msg_kind = (kind >= 0 && kind <= 255) ? (uint8_t)kind : 0u;
        out_meta->parent_id = sdb_column_id(stmt, 4);
        out_meta->target_message_id = sdb_column_id(stmt, 5);
        out_meta->broadcast_to_channel = sqlite3_column_int(stmt, 6) != 0;
        sqlite3_int64 rc_count = sqlite3_column_int64(stmt, 7);
        out_meta->reply_count = (rc_count > 0 && rc_count <= (sqlite3_int64)UINT32_MAX)
                                    ? (uint32_t)rc_count : 0u;
        out_meta->last_reply_at_ms = sqlite3_column_int64(stmt, 8);
        out_meta->edited_at_ms = sqlite3_column_int64(stmt, 9);
        out_meta->deleted = sqlite3_column_int(stmt, 10) != 0;
        *out_found = true;
        sqlite3_reset(stmt);
        return ERR_OK;
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_bump_thread_reply(ServerDb *db, uint64_t parent_id, int64_t reply_at_ms) {
    if (db == NULL || parent_id == 0 || !sdb_id_fits(parent_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_BUMP_THREAD_REPLY);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)parent_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, reply_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_mark_message_edited(ServerDb *db, uint64_t target_message_id, int64_t edited_at_ms) {
    if (db == NULL || target_message_id == 0 || !sdb_id_fits(target_message_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MARK_MSG_EDITED);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)target_message_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, edited_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_mark_message_deleted(ServerDb *db, uint64_t target_message_id) {
    if (db == NULL || target_message_id == 0 || !sdb_id_fits(target_message_id)) {
        return ERR_INVALID_ARG;
    }
    bool found = false;
    SdbMessageMeta meta = {0};
    ErrCode err = sdb_get_message_meta(db, target_message_id, &found, &meta);
    if (err != ERR_OK) {
        return err;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MARK_MSG_DELETED);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)target_message_id);
    err = sdb_step_write(db, stmt, rc, NULL);
    if (err == ERR_OK && found && !meta.deleted && meta.parent_id != 0) {
        sqlite3_stmt *dec = sdb_stmt(db, SDB_STMT_DEC_THREAD_REPLY);
        int drc = sqlite3_bind_int64(dec, 1, (sqlite3_int64)meta.parent_id);
        err = sdb_step_write(db, dec, drc, NULL);
    }
    return err;
}

ErrCode sdb_record_is_redacted(ServerDb *db, uint64_t message_id, bool *out_redacted) {
    if (db == NULL || out_redacted == NULL || message_id == 0 || !sdb_id_fits(message_id)) {
        return ERR_INVALID_ARG;
    }
    *out_redacted = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_RECORD_REDACTED);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)message_id);
    rc = (rc == SQLITE_OK) ? sqlite3_step(stmt) : rc;
    if (rc == SQLITE_ROW) {
        *out_redacted = true;
        sqlite3_reset(stmt);
        return ERR_OK;
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_redact_message(ServerDb *db, uint64_t channel_id, uint64_t message_id, uint64_t author_id) {
    if (db == NULL || channel_id == 0 || message_id == 0 || !sdb_id_fits(channel_id) || !sdb_id_fits(message_id) ||
        !sdb_id_fits(author_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REDACT_MESSAGE);
    int rc = sdb_bind_id(stmt, 1, message_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, channel_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 3, author_id);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}
