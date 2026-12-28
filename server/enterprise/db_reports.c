#include "enterprise/db_reports.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_REPORTS_SQL[] = {
    {SDB_STMT_INSERT_REPORT,
     "INSERT INTO reports (channel_id, message_id, reporter_id, author_id, reason, note, sealed, created_at_ms)"
     " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8);"},
    {SDB_STMT_REPORT_BRIEF,
     "SELECT channel_id, message_id, reporter_id, author_id, reason, status, action, created_at_ms"
     " FROM reports WHERE id = ?1;"},
    {SDB_STMT_REPORTS_AFTER,
     "SELECT id, channel_id, message_id, reporter_id, author_id, reason, status, action, created_at_ms, note,"
     " sealed FROM reports WHERE (?1 = 1 OR status = 0) AND id > ?2 ORDER BY id LIMIT ?3;"},
    {SDB_STMT_RESOLVE_REPORT,
     "UPDATE reports SET status = 1, action = ?2, resolved_by = ?3, resolved_at_ms = ?4 WHERE id = ?1;"},
    {SDB_STMT_COUNT_OPEN_REPORTS,
     "SELECT COUNT(*) FROM reports WHERE status = 0;"},
    {SDB_STMT_INSERT_WARNING,
     "INSERT INTO pending_warnings (user_id, channel_id, message_id, by_user_id, note, created_at_ms)"
     " VALUES (?1, ?2, ?3, ?4, ?5, ?6);"},
    {SDB_STMT_WARNINGS_AFTER,
     "SELECT id, channel_id, message_id, by_user_id, note"
     " FROM pending_warnings WHERE user_id = ?1 AND id > ?2 ORDER BY id LIMIT ?3;"},
    {SDB_STMT_DELETE_WARNINGS_UP_TO,
     "DELETE FROM pending_warnings WHERE user_id = ?1 AND id <= ?2;"},
    {SDB_STMT_DELETE_USER_WARNINGS,
     "DELETE FROM pending_warnings WHERE user_id = ?1;"},
};

const SdbStmtTable SDB_TABLE_REPORTS = {SDB_REPORTS_SQL, sizeof(SDB_REPORTS_SQL) / sizeof(SDB_REPORTS_SQL[0])};

static int sdb_bind_report(sqlite3_stmt *stmt, const SdbReport *r, int64_t now_ms) {
    int rc = sdb_bind_id(stmt, 1, r->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, r->message_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 3, r->reporter_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 4, r->author_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 5, (int)r->reason);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 6, r->note);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_blob_or_null(stmt, 7, r->sealed);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 8, (sqlite3_int64)now_ms);
    }
    return rc;
}

static void sdb_read_report(sqlite3_stmt *stmt, int first, SdbReport *out) {
    out->channel_id = sdb_column_id(stmt, first + 0);
    out->message_id = sdb_column_id(stmt, first + 1);
    out->reporter_id = sdb_column_id(stmt, first + 2);
    out->author_id = sdb_column_id(stmt, first + 3);
    out->reason = sdb_column_u8(stmt, first + 4);
    out->status = sdb_column_u8(stmt, first + 5);
    out->action = sdb_column_u8(stmt, first + 6);
    out->created_at_ms = (int64_t)sqlite3_column_int64(stmt, first + 7);
}

ErrCode sdb_insert_report(ServerDb *db, const SdbReport *report, int64_t now_ms, uint64_t *out_id) {
    if (db == NULL || report == NULL || out_id == NULL || report->note.len > SDB_MAX_REPORT_NOTE_BYTES ||
        report->sealed.len > SDB_MAX_REPORT_SEALED_BYTES || !sdb_id_fits(report->channel_id) ||
        !sdb_id_fits(report->message_id) || !sdb_id_fits(report->reporter_id) ||
        !sdb_id_fits(report->author_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_REPORT);
    return sdb_step_write(db, stmt, sdb_bind_report(stmt, report, now_ms), out_id);
}

ErrCode sdb_report_brief(ServerDb *db, uint64_t report_id, bool *out_found, SdbReport *out) {
    if (db == NULL || out_found == NULL || out == NULL || !sdb_id_fits(report_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    memset(out, 0, sizeof(*out));
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REPORT_BRIEF);
    int rc = sdb_bind_id(stmt, 1, report_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    if (rc == SQLITE_ROW) {
        *out_found = true;
        out->id = report_id;
        sdb_read_report(stmt, 0, out);
        rc = SQLITE_DONE;
    }
    return sdb_finish_rows(db, stmt, rc);
}

ErrCode sdb_visit_reports(ServerDb *db, bool include_resolved, uint64_t after_id, uint32_t limit,
                          SdbReportVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REPORTS_AFTER);
    int rc = sqlite3_bind_int(stmt, 1, include_resolved ? 1 : 0);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, after_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbReport row = {0};
        row.id = sdb_column_id(stmt, 0);
        sdb_read_report(stmt, 1, &row);
        row.note = sdb_column_text(stmt, 9);
        const void *sealed = sqlite3_column_blob(stmt, 10);
        int sealed_len = sqlite3_column_bytes(stmt, 10);
        if (sealed != NULL && sealed_len > 0) {
            row.sealed = bytes_make(sealed, (size_t)sealed_len);
        }
        if (!visit(&row, userdata)) {
            rc = SQLITE_DONE;
            break;
        }
        rc = SQLITE_OK;
    }
    return sdb_finish_rows(db, stmt, (rc == SQLITE_OK) ? SQLITE_DONE : rc);
}

ErrCode sdb_resolve_report(ServerDb *db, uint64_t report_id, uint8_t action, uint64_t by_user_id, int64_t now_ms) {
    if (db == NULL || !sdb_id_fits(report_id) || !sdb_id_fits(by_user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_RESOLVE_REPORT);
    int rc = sdb_bind_id(stmt, 1, report_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 2, (int)action);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 3, by_user_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)now_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_count_open_reports(ServerDb *db, uint32_t *out_count) {
    if (db == NULL || out_count == NULL) {
        return ERR_INVALID_ARG;
    }
    return sdb_count_row(sdb_stmt(db, SDB_STMT_COUNT_OPEN_REPORTS), SQLITE_OK, out_count);
}

static int sdb_bind_warning(sqlite3_stmt *stmt, const SdbWarning *w, int64_t now_ms) {
    int rc = sdb_bind_id(stmt, 1, w->user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, w->channel_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 3, w->message_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 4, w->by_user_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 5, w->note);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 6, (sqlite3_int64)now_ms);
    }
    return rc;
}

ErrCode sdb_insert_warning(ServerDb *db, const SdbWarning *warning, int64_t now_ms, uint64_t *out_id) {
    if (db == NULL || warning == NULL || warning->user_id == 0 || warning->channel_id == 0 ||
        warning->note.len > SDB_MAX_REPORT_NOTE_BYTES || !sdb_id_fits(warning->user_id) ||
        !sdb_id_fits(warning->channel_id) || !sdb_id_fits(warning->message_id) ||
        !sdb_id_fits(warning->by_user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_WARNING);
    return sdb_step_write(db, stmt, sdb_bind_warning(stmt, warning, now_ms), out_id);
}

ErrCode sdb_visit_warnings(ServerDb *db, uint64_t user_id, uint64_t after_id, uint32_t limit,
                           SdbWarningVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || user_id == 0 || limit == 0 || !sdb_id_fits(user_id) ||
        !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_WARNINGS_AFTER);
    int rc = sdb_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, after_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbWarning row = {
            .id = sdb_column_id(stmt, 0),
            .user_id = user_id,
            .channel_id = sdb_column_id(stmt, 1),
            .message_id = sdb_column_id(stmt, 2),
            .by_user_id = sdb_column_id(stmt, 3),
            .note = sdb_column_text(stmt, 4),
        };
        if (!visit(&row, userdata)) {
            rc = SQLITE_DONE;
            break;
        }
        rc = SQLITE_OK;
    }
    return sdb_finish_rows(db, stmt, (rc == SQLITE_OK) ? SQLITE_DONE : rc);
}

ErrCode sdb_delete_warnings_up_to(ServerDb *db, uint64_t user_id, uint64_t max_id) {
    if (db == NULL || user_id == 0 || max_id == 0 || !sdb_id_fits(user_id) || !sdb_id_fits(max_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_WARNINGS_UP_TO);
    return sdb_step_write(db, stmt, sdb_bind_pair(stmt, user_id, max_id), NULL);
}
