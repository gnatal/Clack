// Part 14B persistence: saved items ("Later"), reminders, local scheduled
// message previews, and personal sync metadata. Parameterized SQL only.

#include "db/db_internal.h"

#include <string.h>

static void db_copy_bounded_str(char *dst, size_t cap, StrSlice src, size_t *out_len) {
    if (cap == 0) {
        return;
    }
    size_t n = (src.len < cap) ? src.len : (cap - 1u);
    if (n > 0 && src.ptr != NULL) {
        memcpy(dst, src.ptr, n);
    }
    dst[n] = '\0';
    if (out_len != NULL) {
        *out_len = n;
    }
}

static ErrCode db_bind_u64_or_zero(sqlite3_stmt *stmt, int index, uint64_t v) {
    if (v > (uint64_t)INT64_MAX) {
        return ERR_INVALID_ARG;
    }
    return (sqlite3_bind_int64(stmt, index, (int64_t)v) == SQLITE_OK) ? ERR_OK : ERR_DB;
}

ErrCode db_upsert_bookmark(DbContext *db, const DbBookmark *b) {
    if (db == NULL || b == NULL || b->message_id == 0 || b->channel_id == 0 ||
        b->saved_at_ms < 0 || b->due_at_ms < 0 || b->status > 2u) {
        return ERR_INVALID_ARG;
    }
    StrSlice preview = str_from_cstr(b->preview);
    if (!db_text_is_sane(preview, DB_BOOKMARK_PREVIEW_MAX, true)) {
        return ERR_INVALID_UTF8;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_UPSERT_BOOKMARK);
    ErrCode err = db_bind_id(stmt, 1, b->message_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, b->channel_id);
    }
    if (err == ERR_OK) {
        err = db_bind_u64_or_zero(stmt, 3, b->author_id);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 4, b->saved_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 5, b->due_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK && sqlite3_bind_int(stmt, 6, (int)b->status) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 7, preview);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_delete_bookmark(DbContext *db, uint64_t message_id) {
    if (db == NULL || message_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_BOOKMARK);
    return db_step_write(db, stmt, db_bind_id(stmt, 1, message_id), NULL);
}

ErrCode db_clear_bookmarks(DbContext *db) {
    if (db == NULL) {
        return ERR_INVALID_ARG;
    }
    return db_step_write(db, db_stmt(db, DB_STMT_CLEAR_BOOKMARKS), ERR_OK, NULL);
}

ErrCode db_load_bookmarks(DbContext *db, uint32_t limit, DbBookmarkVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || limit == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_BOOKMARKS);
    if (sqlite3_bind_int(stmt, 1, (int)(limit <= DB_MAX_BOOKMARKS ? limit : DB_MAX_BOOKMARKS)) != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        int st = sqlite3_column_int(stmt, 5);
        StrSlice preview = db_column_text(stmt, 6);
        DbBookmark b = {
            .message_id = db_column_id(stmt, 0),
            .channel_id = db_column_id(stmt, 1),
            .author_id = db_column_id(stmt, 2),
            .saved_at_ms = sqlite3_column_int64(stmt, 3),
            .due_at_ms = sqlite3_column_int64(stmt, 4),
            .status = (st >= 0 && st <= 2) ? (uint8_t)st : 0u,
        };
        if (b.message_id != 0 && b.channel_id != 0 && b.saved_at_ms >= 0 && b.due_at_ms >= 0 &&
            db_text_is_sane(preview, DB_BOOKMARK_PREVIEW_MAX, true)) {
            db_copy_bounded_str(b.preview, sizeof(b.preview), preview, NULL);
            visit(&b, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_upsert_reminder(DbContext *db, const DbReminder *r) {
    if (db == NULL || r == NULL || r->id == 0 || r->remind_at_ms <= 0 ||
        r->created_at_ms < 0 || r->state > 1u) {
        return ERR_INVALID_ARG;
    }
    StrSlice text = str_from_cstr(r->text);
    if (!db_text_is_sane(text, DB_REMINDER_TEXT_MAX, true)) {
        return ERR_INVALID_UTF8;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_UPSERT_REMINDER);
    ErrCode err = db_bind_id(stmt, 1, r->id);
    if (err == ERR_OK) {
        err = db_bind_u64_or_zero(stmt, 2, r->channel_id);
    }
    if (err == ERR_OK) {
        err = db_bind_u64_or_zero(stmt, 3, r->message_id);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 4, r->remind_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 5, r->created_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK && sqlite3_bind_int(stmt, 6, (int)r->state) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 7, text);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_delete_reminder(DbContext *db, uint64_t id) {
    if (db == NULL || id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_REMINDER);
    return db_step_write(db, stmt, db_bind_id(stmt, 1, id), NULL);
}

ErrCode db_clear_reminders(DbContext *db) {
    if (db == NULL) {
        return ERR_INVALID_ARG;
    }
    return db_step_write(db, db_stmt(db, DB_STMT_CLEAR_REMINDERS), ERR_OK, NULL);
}

ErrCode db_load_reminders(DbContext *db, uint32_t limit, DbReminderVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || limit == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_REMINDERS);
    if (sqlite3_bind_int(stmt, 1, (int)(limit <= DB_MAX_REMINDERS ? limit : DB_MAX_REMINDERS)) != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        int st = sqlite3_column_int(stmt, 5);
        StrSlice text = db_column_text(stmt, 6);
        DbReminder r = {
            .id = db_column_id(stmt, 0),
            .channel_id = db_column_id(stmt, 1),
            .message_id = db_column_id(stmt, 2),
            .remind_at_ms = sqlite3_column_int64(stmt, 3),
            .created_at_ms = sqlite3_column_int64(stmt, 4),
            .state = (st == 1) ? 1u : 0u,
        };
        if (r.id != 0 && r.remind_at_ms > 0 && r.created_at_ms >= 0 &&
            db_text_is_sane(text, DB_REMINDER_TEXT_MAX, true)) {
            db_copy_bounded_str(r.text, sizeof(r.text), text, NULL);
            visit(&r, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_upsert_scheduled_draft(DbContext *db, const DbScheduledDraft *d) {
    if (db == NULL || d == NULL || d->scheduled_id == 0 || d->channel_id == 0 || d->deliver_at_ms <= 0 ||
        d->body_len > DB_SCHEDULED_BODY_MAX) {
        return ERR_INVALID_ARG;
    }
    StrSlice body = str_make(d->body, d->body_len);
    if (!db_text_is_sane(body, DB_SCHEDULED_BODY_MAX, true)) {
        return ERR_INVALID_UTF8;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_UPSERT_SCHEDULED_DRAFT);
    ErrCode err = db_bind_id(stmt, 1, d->scheduled_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, d->channel_id);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 3, d->deliver_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 4, body);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_delete_scheduled_draft(DbContext *db, uint64_t scheduled_id) {
    if (db == NULL || scheduled_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_SCHEDULED_DRAFT);
    return db_step_write(db, stmt, db_bind_id(stmt, 1, scheduled_id), NULL);
}

ErrCode db_clear_scheduled_drafts(DbContext *db) {
    if (db == NULL) {
        return ERR_INVALID_ARG;
    }
    return db_step_write(db, db_stmt(db, DB_STMT_CLEAR_SCHEDULED_DRAFTS), ERR_OK, NULL);
}

ErrCode db_load_scheduled_drafts(DbContext *db, uint32_t limit, DbScheduledDraftVisitor visit,
                                 void *userdata) {
    if (db == NULL || visit == NULL || limit == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_SCHEDULED_DRAFTS);
    if (sqlite3_bind_int(stmt, 1, (int)(limit <= DB_MAX_SCHEDULED_DRAFTS ? limit : DB_MAX_SCHEDULED_DRAFTS)) !=
        SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        StrSlice body = db_column_text(stmt, 3);
        DbScheduledDraft d = {
            .scheduled_id = db_column_id(stmt, 0),
            .channel_id = db_column_id(stmt, 1),
            .deliver_at_ms = sqlite3_column_int64(stmt, 2),
        };
        if (d.scheduled_id != 0 && d.channel_id != 0 && d.deliver_at_ms > 0 &&
            db_text_is_sane(body, DB_SCHEDULED_BODY_MAX, true)) {
            db_copy_bounded_str(d.body, sizeof(d.body), body, &d.body_len);
            visit(&d, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_get_personal_sync_version(DbContext *db, uint64_t *out_version) {
    if (db == NULL || out_version == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_version = 0;
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_GET_PERSONAL_SYNC_VER);
    int rc = sqlite3_step(stmt);
    ErrCode err = ERR_OK;
    if (rc == SQLITE_ROW) {
        int64_t v = sqlite3_column_int64(stmt, 0);
        *out_version = (v > 0) ? (uint64_t)v : 0u;
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode db_set_personal_sync_version(DbContext *db, uint64_t version) {
    if (db == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SET_PERSONAL_SYNC_VER);
    return db_step_write(db, stmt, db_bind_u64_or_zero(stmt, 1, version), NULL);
}
