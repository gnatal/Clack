#include "db/db_internal.h"

#include <string.h>

ErrCode db_set_channel_prefs(DbContext *db, const DbChannelPrefs *prefs) {
    if (db == NULL || prefs == NULL || prefs->channel_id == 0 || prefs->notify_level > DB_NOTIFY_LEVEL_MAX) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_UPSERT_CHANNEL_PREFS);
    ErrCode err = db_bind_id(stmt, 1, prefs->channel_id);
    if (err == ERR_OK && sqlite3_bind_int(stmt, 2, (int)prefs->notify_level) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK && sqlite3_bind_int(stmt, 3, prefs->is_muted ? 1 : 0) != SQLITE_OK) {
        err = ERR_DB;
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_load_channel_prefs(DbContext *db, DbChannelPrefsVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_CHANNEL_PREFS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        int level = sqlite3_column_int(stmt, 1);
        DbChannelPrefs prefs = {
            .channel_id = db_column_id(stmt, 0),
            .is_muted = sqlite3_column_int(stmt, 2) != 0,
        };
        if (prefs.channel_id != 0 && level >= 0 && level <= (int)DB_NOTIFY_LEVEL_MAX) {
            prefs.notify_level = (uint8_t)level;
            visit(&prefs, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

static ErrCode db_bind_activity(sqlite3_stmt *stmt, const DbActivity *a, StrSlice preview) {
    ErrCode err = db_bind_id(stmt, 1, a->message_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, a->channel_id);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 3, a->author_id);
    }
    if (err == ERR_OK && sqlite3_bind_int(stmt, 4, (int)a->kind) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 5, a->at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK && sqlite3_bind_int(stmt, 6, a->is_read ? 1 : 0) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 7, preview);
    }
    return err;
}

ErrCode db_add_activity(DbContext *db, const DbActivity *activity) {
    if (db == NULL || activity == NULL || activity->message_id == 0 || activity->channel_id == 0 ||
        activity->author_id == 0 || activity->kind > DB_ACTIVITY_KIND_MAX || activity->at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    StrSlice preview = str_from_cstr(activity->preview);
    if (!db_text_is_sane(preview, DB_ACTIVITY_PREVIEW_MAX, true)) {
        return ERR_INVALID_UTF8;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_INSERT_ACTIVITY);
    ErrCode err = db_step_write(db, stmt, db_bind_activity(stmt, activity, preview), NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = db_stmt(db, DB_STMT_TRIM_ACTIVITY);
    err = (sqlite3_bind_int(stmt, 1, (int)DB_MAX_ACTIVITY) == SQLITE_OK) ? ERR_OK : ERR_DB;
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_mark_activity_read(DbContext *db, uint64_t message_id) {
    if (db == NULL) {
        return ERR_INVALID_ARG;
    }
    if (message_id == 0) {
        return db_step_write(db, db_stmt(db, DB_STMT_MARK_ALL_ACTIVITY_READ), ERR_OK, NULL);
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_MARK_ACTIVITY_READ);
    return db_step_write(db, stmt, db_bind_id(stmt, 1, message_id), NULL);
}

static bool db_read_activity_row(sqlite3_stmt *stmt, DbActivity *out) {
    int kind = sqlite3_column_int(stmt, 3);
    StrSlice preview = db_column_text(stmt, 6);
    *out = (DbActivity){
        .message_id = db_column_id(stmt, 0),
        .channel_id = db_column_id(stmt, 1),
        .author_id = db_column_id(stmt, 2),
        .at_ms = sqlite3_column_int64(stmt, 4),
        .is_read = sqlite3_column_int(stmt, 5) != 0,
    };
    if (out->message_id == 0 || out->channel_id == 0 || out->author_id == 0 || out->at_ms < 0 || kind < 0 ||
        kind > (int)DB_ACTIVITY_KIND_MAX || !db_text_is_sane(preview, DB_ACTIVITY_PREVIEW_MAX, true)) {
        return false;
    }
    out->kind = (uint8_t)kind;
    if (preview.len > 0) {
        memcpy(out->preview, preview.ptr, preview.len);
    }
    out->preview[preview.len] = '\0';
    return true;
}

ErrCode db_load_activity(DbContext *db, uint32_t limit, DbActivityVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || limit == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_ACTIVITY);
    uint32_t capped = (limit <= DB_MAX_ACTIVITY) ? limit : DB_MAX_ACTIVITY;
    if (sqlite3_bind_int(stmt, 1, (int)capped) != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbActivity a;
        if (db_read_activity_row(stmt, &a)) {
            visit(&a, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

static ErrCode db_bind_mod_warning(sqlite3_stmt *stmt, const DbModWarning *w, StrSlice note) {
    ErrCode err = db_bind_id(stmt, 1, w->id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, w->channel_id);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 3, w->message_id);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 4, w->by_user_id);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 5, w->received_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 6, note);
    }
    return err;
}

ErrCode db_add_moderation_warning(DbContext *db, const DbModWarning *warning) {
    if (db == NULL || warning == NULL || warning->id == 0 || warning->channel_id == 0 ||
        warning->received_at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    StrSlice note = str_from_cstr(warning->note);
    if (!db_text_is_sane(note, DB_MOD_WARNING_NOTE_MAX, true)) {
        return ERR_INVALID_UTF8;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_INSERT_MOD_WARNING);
    ErrCode err = db_step_write(db, stmt, db_bind_mod_warning(stmt, warning, note), NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = db_stmt(db, DB_STMT_TRIM_MOD_WARNINGS);
    err = (sqlite3_bind_int(stmt, 1, (int)DB_MAX_MOD_WARNINGS) == SQLITE_OK) ? ERR_OK : ERR_DB;
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_delete_moderation_warning(DbContext *db, uint64_t id) {
    if (db == NULL || id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_MOD_WARNING);
    return db_step_write(db, stmt, db_bind_id(stmt, 1, id), NULL);
}

static bool db_read_mod_warning_row(sqlite3_stmt *stmt, DbModWarning *out) {
    StrSlice note = db_column_text(stmt, 5);
    *out = (DbModWarning){
        .id = db_column_id(stmt, 0),
        .channel_id = db_column_id(stmt, 1),
        .message_id = db_column_id(stmt, 2),
        .by_user_id = db_column_id(stmt, 3),
        .received_at_ms = sqlite3_column_int64(stmt, 4),
    };
    if (out->id == 0 || out->channel_id == 0 || out->received_at_ms < 0 ||
        !db_text_is_sane(note, DB_MOD_WARNING_NOTE_MAX, true)) {
        return false;
    }
    if (note.len > 0) {
        memcpy(out->note, note.ptr, note.len);
    }
    out->note[note.len] = '\0';
    return true;
}

ErrCode db_load_moderation_warnings(DbContext *db, uint32_t limit, DbModWarningVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || limit == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_MOD_WARNINGS);
    uint32_t capped = (limit <= DB_MAX_MOD_WARNINGS) ? limit : DB_MAX_MOD_WARNINGS;
    if (sqlite3_bind_int(stmt, 1, (int)capped) != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbModWarning w = {0};
        if (db_read_mod_warning_row(stmt, &w)) {
            visit(&w, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}
