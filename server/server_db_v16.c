// Part 21 (protocol v19): roles and bans, channel posting policy and
// managers, emote management, the hash-chained audit log, reported messages,
// retention rules and blob garbage collection, and information barriers.
// Every query is a prepared statement with bound parameters; rows read back
// are validated by the hub like wire input.

#include <string.h>

#include "core/log.h"
#include "server_db_internal.h"

static const char *const SDB16_SQL[SDB16_COUNT] = {
    [SDB16_LOAD_USER_ADMIN] =
        "SELECT id, role, banned_at_ms IS NOT NULL, quota_bytes, COALESCE(sso_subject, ''), created_at_ms"
        " FROM users ORDER BY id;",
    [SDB16_SET_ROLE] = "UPDATE users SET role = ?2 WHERE id = ?1;",
    [SDB16_SET_BANNED] = "UPDATE users SET banned_at_ms = ?2 WHERE id = ?1;",
    [SDB16_CLEAR_BANNED] = "UPDATE users SET banned_at_ms = NULL WHERE id = ?1;",
    [SDB16_SET_QUOTA] = "UPDATE users SET quota_bytes = ?2 WHERE id = ?1;",
    [SDB16_SET_SSO_SUBJECT] = "UPDATE users SET sso_subject = ?2 WHERE id = ?1;",
    [SDB16_USER_BY_SSO_SUBJECT] = "SELECT id FROM users WHERE sso_subject = ?1;",
    [SDB16_COUNT_SESSIONS] = "SELECT COUNT(*) FROM sessions WHERE user_id = ?1 AND expires_at_ms > ?2;",
    [SDB16_LOAD_CHANNEL_POLICIES] =
        "SELECT id, posting_policy FROM channels WHERE posting_policy != 0 ORDER BY id;",
    [SDB16_SET_POSTING] = "UPDATE channels SET posting_policy = ?2 WHERE id = ?1;",
    [SDB16_LOAD_MANAGERS] = "SELECT channel_id, user_id FROM channel_managers ORDER BY channel_id, user_id;",
    [SDB16_ADD_MANAGER] = "INSERT OR IGNORE INTO channel_managers (channel_id, user_id) VALUES (?1, ?2);",
    [SDB16_REMOVE_MANAGER] = "DELETE FROM channel_managers WHERE channel_id = ?1 AND user_id = ?2;",
    [SDB16_DELETE_EMOTE] = "DELETE FROM emotes WHERE id = ?1;",
    [SDB16_RENAME_EMOTE] = "UPDATE emotes SET name = ?2 WHERE id = ?1;",
    [SDB16_AUDIT_LAST] = "SELECT id, hash FROM audit_logs ORDER BY id DESC LIMIT 1;",
    [SDB16_AUDIT_INSERT] =
        "INSERT INTO audit_logs (id, at_ms, actor_id, action, target_kind, target_id, detail, prev_hash, hash)"
        " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9);",
    [SDB16_AUDIT_AFTER] =
        "SELECT id, at_ms, actor_id, action, target_kind, target_id, detail, prev_hash, hash"
        " FROM audit_logs WHERE id > ?1 ORDER BY id LIMIT ?2;",
    [SDB16_AUDIT_BEFORE] =
        "SELECT id, at_ms, actor_id, action, target_kind, target_id, detail, prev_hash, hash"
        " FROM audit_logs WHERE (?1 = 0 OR id < ?1) ORDER BY id DESC LIMIT ?2;",
    [SDB16_INSERT_REPORT] =
        "INSERT INTO reports (channel_id, message_id, reporter_id, author_id, reason, note, sealed, created_at_ms)"
        " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8);",
    [SDB16_REPORT_BRIEF] =
        "SELECT channel_id, message_id, reporter_id, author_id, reason, status, action, created_at_ms"
        " FROM reports WHERE id = ?1;",
    [SDB16_REPORTS_AFTER] =
        "SELECT id, channel_id, message_id, reporter_id, author_id, reason, status, action, created_at_ms, note,"
        " sealed FROM reports WHERE (?1 = 1 OR status = 0) AND id > ?2 ORDER BY id LIMIT ?3;",
    [SDB16_RESOLVE_REPORT] =
        "UPDATE reports SET status = 1, action = ?2, resolved_by = ?3, resolved_at_ms = ?4 WHERE id = ?1;",
    [SDB16_COUNT_OPEN_REPORTS] = "SELECT COUNT(*) FROM reports WHERE status = 0;",
    [SDB16_LOAD_RETENTION] = "SELECT channel_id, days FROM retention_rules ORDER BY channel_id;",
    [SDB16_SET_RETENTION] = "INSERT OR REPLACE INTO retention_rules (channel_id, days) VALUES (?1, ?2);",
    [SDB16_DELETE_RETENTION] = "DELETE FROM retention_rules WHERE channel_id = ?1;",
    [SDB16_CHANNEL_BLOB_SHAS] =
        "SELECT cb.sha, COALESCE(b.size, 0) FROM channel_blobs cb LEFT JOIN blobs b ON b.sha = cb.sha"
        " WHERE cb.channel_id = ?1 LIMIT ?2;",
    [SDB16_DELETE_CHANNEL_BLOB] = "DELETE FROM channel_blobs WHERE channel_id = ?1 AND sha = ?2;",
    // A blob stays while anything can still show it: a message attachment,
    // an emote, an avatar or a message waiting to be delivered.
    [SDB16_ORPHAN_BLOBS] =
        "SELECT b.sha, b.size FROM blobs b WHERE b.created_at_ms < ?1"
        " AND NOT EXISTS (SELECT 1 FROM channel_blobs cb WHERE cb.sha = b.sha)"
        " AND NOT EXISTS (SELECT 1 FROM emotes e WHERE e.sha = b.sha)"
        " AND NOT EXISTS (SELECT 1 FROM users u WHERE u.avatar_small_sha = b.sha OR u.avatar_large_sha = b.sha)"
        " AND NOT EXISTS (SELECT 1 FROM scheduled_messages s WHERE s.blob_sha = b.sha)"
        " LIMIT ?2;",
    [SDB16_BLOB_OWNERS] = "SELECT user_id FROM blob_owners WHERE sha = ?1 LIMIT ?2;",
    [SDB16_LOAD_BARRIERS] = "SELECT group_a, group_b FROM info_barriers ORDER BY group_a, group_b;",
    [SDB16_SET_BARRIER] =
        "INSERT OR IGNORE INTO info_barriers (group_a, group_b, created_at_ms) VALUES (?1, ?2, ?3);",
    [SDB16_CLEAR_BARRIER] = "DELETE FROM info_barriers WHERE group_a = ?1 AND group_b = ?2;",
    [SDB16_REDACT_MESSAGE] =
        "INSERT INTO message_meta (message_id, channel_id, author_id, deleted) VALUES (?1, ?2, ?3, 1)"
        " ON CONFLICT (message_id) DO UPDATE SET deleted = 1;",
    [SDB16_GET_USER_ROLE] =
        "SELECT role, banned_at_ms IS NOT NULL OR deactivated_at_ms IS NOT NULL FROM users WHERE id = ?1;",
};

ErrCode sdb_v16_prepare(ServerDb *db) {
    for (size_t i = 0; i < SDB16_COUNT; i++) {
        if (sqlite3_prepare_v2(db->handle, SDB16_SQL[i], -1, &db->stmts16[i], NULL) != SQLITE_OK) {
            LOG_ERROR("sqlite prepare failed: %s", sqlite3_errmsg(db->handle));
            return ERR_DB;
        }
    }
    return ERR_OK;
}

void sdb_v16_finalize(ServerDb *db) {
    for (size_t i = 0; i < SDB16_COUNT; i++) {
        sqlite3_finalize(db->stmts16[i]);  // NULL-safe.
        db->stmts16[i] = NULL;
    }
}

static sqlite3_stmt *sdb16(ServerDb *db, Sdb16Stmt which) {
    sqlite3_stmt *stmt = db->stmts16[which];
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return stmt;
}

static int sdb16_bind_id(sqlite3_stmt *stmt, int index, uint64_t id) {
    return sqlite3_bind_int64(stmt, index, (sqlite3_int64)id);
}

static int sdb16_bind_text(sqlite3_stmt *stmt, int index, StrSlice text) {
    if (text.len > (size_t)INT32_MAX) {
        return SQLITE_TOOBIG;
    }
    return sqlite3_bind_text(stmt, index, (text.len > 0) ? text.ptr : "", (int)text.len, SQLITE_TRANSIENT);
}

static int sdb16_bind_sha(sqlite3_stmt *stmt, int index, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    return sqlite3_bind_blob(stmt, index, sha256, ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
}

// Two-id write (both must fit SQLite's signed integers).
static ErrCode sdb16_write_ids(ServerDb *db, Sdb16Stmt which, uint64_t a, uint64_t b) {
    if (db == NULL || !sdb_id_fits(a) || !sdb_id_fits(b)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, which);
    int rc = sdb16_bind_id(stmt, 1, a);
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 2, b);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static ErrCode sdb16_finish_rows(ServerDb *db, sqlite3_stmt *stmt, int rc) {
    sqlite3_reset(stmt);
    if (rc != SQLITE_DONE) {
        LOG_ERROR("server db read failed: %s", sqlite3_errmsg(db->handle));
        return ERR_DB;
    }
    return ERR_OK;
}

static ErrCode sdb16_visit_pairs(ServerDb *db, Sdb16Stmt which, SdbIdPairVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, which);
    int rc = SQLITE_DONE;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        visit(sdb_column_id(stmt, 0), sdb_column_id(stmt, 1), userdata);
    }
    return sdb16_finish_rows(db, stmt, rc);
}

static ErrCode sdb16_count(sqlite3_stmt *stmt, int bind_rc, uint32_t *out_count) {
    int rc = (bind_rc == SQLITE_OK) ? sqlite3_step(stmt) : bind_rc;
    if (rc != SQLITE_ROW) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    sqlite3_int64 n = sqlite3_column_int64(stmt, 0);
    *out_count = (n > 0 && n <= (sqlite3_int64)UINT32_MAX) ? (uint32_t)n : 0u;
    sqlite3_reset(stmt);
    return ERR_OK;
}

// ===========================================================================
// Users
// ===========================================================================

ErrCode sdb_load_user_admin(ServerDb *db, SdbUserAdminVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_LOAD_USER_ADMIN);
    int rc = SQLITE_DONE;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbUserAdmin row = {0};
        row.user_id = sdb_column_id(stmt, 0);
        int role = sqlite3_column_int(stmt, 1);
        row.role = (role >= 0 && role <= 255) ? (uint8_t)role : 0xFFu;
        row.is_banned = sqlite3_column_int(stmt, 2) != 0;
        row.quota_bytes = sdb_column_id(stmt, 3);
        row.sso_subject = sdb_column_text(stmt, 4);
        sqlite3_int64 created = sqlite3_column_int64(stmt, 5);
        row.created_at_ms = (created > 0) ? (int64_t)created : 0;
        visit(&row, userdata);
    }
    return sdb16_finish_rows(db, stmt, rc);
}

ErrCode sdb_set_user_role(ServerDb *db, uint64_t user_id, uint8_t role) {
    return sdb16_write_ids(db, SDB16_SET_ROLE, user_id, role);
}

ErrCode sdb_set_user_banned(ServerDb *db, uint64_t user_id, int64_t banned_at_ms) {
    if (banned_at_ms <= 0) {
        if (db == NULL || !sdb_id_fits(user_id)) {
            return ERR_INVALID_ARG;
        }
        sqlite3_stmt *stmt = sdb16(db, SDB16_CLEAR_BANNED);
        return sdb_step_write(db, stmt, sdb16_bind_id(stmt, 1, user_id), NULL);
    }
    return sdb16_write_ids(db, SDB16_SET_BANNED, user_id, (uint64_t)banned_at_ms);
}

ErrCode sdb_set_user_quota(ServerDb *db, uint64_t user_id, uint64_t quota_bytes) {
    return sdb16_write_ids(db, SDB16_SET_QUOTA, user_id, quota_bytes);
}

ErrCode sdb_set_user_sso_subject(ServerDb *db, uint64_t user_id, StrSlice subject) {
    if (db == NULL || !sdb_id_fits(user_id) || subject.len == 0 || subject.len > SDB_MAX_SSO_SUBJECT_BYTES) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_SET_SSO_SUBJECT);
    int rc = sdb16_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_text(stmt, 2, subject);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_find_user_by_sso_subject(ServerDb *db, StrSlice subject, bool *out_found, uint64_t *out_user_id) {
    if (db == NULL || out_found == NULL || out_user_id == NULL || subject.len > SDB_MAX_SSO_SUBJECT_BYTES) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    *out_user_id = 0;
    sqlite3_stmt *stmt = sdb16(db, SDB16_USER_BY_SSO_SUBJECT);
    int rc = sdb16_bind_text(stmt, 1, subject);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    if (rc == SQLITE_ROW) {
        *out_found = true;
        *out_user_id = sdb_column_id(stmt, 0);
        rc = SQLITE_DONE;
    }
    return sdb16_finish_rows(db, stmt, rc);
}

ErrCode sdb_count_user_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t *out_count) {
    if (db == NULL || out_count == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_COUNT_SESSIONS);
    int rc = sdb16_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)now_ms);
    }
    return sdb16_count(stmt, rc, out_count);
}

// ===========================================================================
// Channels and emotes
// ===========================================================================

ErrCode sdb_load_channel_policies(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb16_visit_pairs(db, SDB16_LOAD_CHANNEL_POLICIES, visit, userdata);
}

ErrCode sdb_set_channel_posting(ServerDb *db, uint64_t channel_id, uint8_t policy) {
    return sdb16_write_ids(db, SDB16_SET_POSTING, channel_id, policy);
}

ErrCode sdb_load_channel_managers(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb16_visit_pairs(db, SDB16_LOAD_MANAGERS, visit, userdata);
}

ErrCode sdb_set_channel_manager(ServerDb *db, uint64_t channel_id, uint64_t user_id, bool is_manager) {
    return sdb16_write_ids(db, is_manager ? SDB16_ADD_MANAGER : SDB16_REMOVE_MANAGER, channel_id, user_id);
}

ErrCode sdb_delete_emote(ServerDb *db, uint64_t emote_id) {
    if (db == NULL || !sdb_id_fits(emote_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_DELETE_EMOTE);
    return sdb_step_write(db, stmt, sdb16_bind_id(stmt, 1, emote_id), NULL);
}

ErrCode sdb_rename_emote(ServerDb *db, uint64_t emote_id, StrSlice name) {
    if (db == NULL || !sdb_id_fits(emote_id) || name.len == 0 || !sdb_text_fits(name)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_RENAME_EMOTE);
    int rc = sdb16_bind_id(stmt, 1, emote_id);
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_text(stmt, 2, name);
    }
    return sdb_step_write(db, stmt, rc, NULL);  // ERR_ALREADY_EXISTS: the name is taken.
}

// ===========================================================================
// Audit log
// ===========================================================================

static bool sdb16_copy_hash(sqlite3_stmt *stmt, int column, uint8_t out[SDB_AUDIT_HASH_BYTES]) {
    const void *blob = sqlite3_column_blob(stmt, column);
    if (blob == NULL || sqlite3_column_bytes(stmt, column) != (int)SDB_AUDIT_HASH_BYTES) {
        memset(out, 0, SDB_AUDIT_HASH_BYTES);
        return false;
    }
    memcpy(out, blob, SDB_AUDIT_HASH_BYTES);
    return true;
}

ErrCode sdb_audit_last(ServerDb *db, bool *out_found, uint64_t *out_id, uint8_t out_hash[SDB_AUDIT_HASH_BYTES]) {
    if (db == NULL || out_found == NULL || out_id == NULL || out_hash == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    *out_id = 0;
    memset(out_hash, 0, SDB_AUDIT_HASH_BYTES);
    sqlite3_stmt *stmt = sdb16(db, SDB16_AUDIT_LAST);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *out_found = true;
        *out_id = sdb_column_id(stmt, 0);
        if (!sdb16_copy_hash(stmt, 1, out_hash)) {
            sqlite3_reset(stmt);
            return ERR_INTEGRITY;
        }
        rc = SQLITE_DONE;
    }
    return sdb16_finish_rows(db, stmt, rc);
}

static int sdb16_bind_audit(sqlite3_stmt *stmt, const SdbAuditRow *row) {
    int rc = sdb16_bind_id(stmt, 1, row->id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)row->at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 3, row->actor_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 4, (int)row->action);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 5, (int)row->target_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 6, row->target_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_text(stmt, 7, row->detail);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 8, row->prev_hash, SDB_AUDIT_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 9, row->hash, SDB_AUDIT_HASH_BYTES, SQLITE_TRANSIENT);
    }
    return rc;
}

ErrCode sdb_audit_insert(ServerDb *db, const SdbAuditRow *row) {
    if (db == NULL || row == NULL || row->id == 0 || !sdb_id_fits(row->id) || !sdb_id_fits(row->actor_id) ||
        !sdb_id_fits(row->target_id) || row->detail.len > SDB_MAX_AUDIT_DETAIL_BYTES) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_AUDIT_INSERT);
    return sdb_step_write(db, stmt, sdb16_bind_audit(stmt, row), NULL);
}

static ErrCode sdb16_visit_audit(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, SdbAuditVisitor visit,
                                 void *userdata) {
    int rc = bind_rc;
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
            SdbAuditRow row = {0};
            row.id = sdb_column_id(stmt, 0);
            row.at_ms = (int64_t)sqlite3_column_int64(stmt, 1);
            row.actor_id = sdb_column_id(stmt, 2);
            int action = sqlite3_column_int(stmt, 3);
            int kind = sqlite3_column_int(stmt, 4);
            row.action = (action >= 0 && action <= 0xFFFF) ? (uint16_t)action : 0u;
            row.target_kind = (kind >= 0 && kind <= 0xFF) ? (uint8_t)kind : 0u;
            row.target_id = sdb_column_id(stmt, 5);
            row.detail = sdb_column_text(stmt, 6);
            // A malformed hash still reaches the visitor: verification fails on it.
            (void)sdb16_copy_hash(stmt, 7, row.prev_hash);
            (void)sdb16_copy_hash(stmt, 8, row.hash);
            if (!visit(&row, userdata)) {
                rc = SQLITE_DONE;
                break;
            }
        }
    }
    return sdb16_finish_rows(db, stmt, rc);
}

ErrCode sdb_audit_visit_after(ServerDb *db, uint64_t after_id, uint32_t limit, SdbAuditVisitor visit,
                              void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_AUDIT_AFTER);
    int rc = sdb16_bind_id(stmt, 1, after_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)limit);
    }
    return sdb16_visit_audit(db, stmt, rc, visit, userdata);
}

ErrCode sdb_audit_visit_before(ServerDb *db, uint64_t before_id, uint32_t limit, SdbAuditVisitor visit,
                               void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(before_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_AUDIT_BEFORE);
    int rc = sdb16_bind_id(stmt, 1, before_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)limit);
    }
    return sdb16_visit_audit(db, stmt, rc, visit, userdata);
}

// ===========================================================================
// Reports
// ===========================================================================

static int sdb16_bind_report(sqlite3_stmt *stmt, const SdbReport *r, int64_t now_ms) {
    int rc = sdb16_bind_id(stmt, 1, r->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 2, r->message_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 3, r->reporter_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 4, r->author_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 5, (int)r->reason);
    }
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_text(stmt, 6, r->note);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_blob_or_null(stmt, 7, r->sealed);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 8, (sqlite3_int64)now_ms);
    }
    return rc;
}

ErrCode sdb_insert_report(ServerDb *db, const SdbReport *report, int64_t now_ms, uint64_t *out_id) {
    if (db == NULL || report == NULL || out_id == NULL || report->note.len > SDB_MAX_REPORT_NOTE_BYTES ||
        report->sealed.len > SDB_MAX_REPORT_SEALED_BYTES || !sdb_id_fits(report->channel_id) ||
        !sdb_id_fits(report->message_id) || !sdb_id_fits(report->reporter_id) ||
        !sdb_id_fits(report->author_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_INSERT_REPORT);
    return sdb_step_write(db, stmt, sdb16_bind_report(stmt, report, now_ms), out_id);
}

static uint8_t sdb16_column_u8(sqlite3_stmt *stmt, int column) {
    int v = sqlite3_column_int(stmt, column);
    return (v >= 0 && v <= 255) ? (uint8_t)v : 0xFFu;
}

// Columns 0..7 of REPORT_BRIEF, or 1..8 of REPORTS_AFTER (offset 1).
static void sdb16_read_report(sqlite3_stmt *stmt, int first, SdbReport *out) {
    out->channel_id = sdb_column_id(stmt, first + 0);
    out->message_id = sdb_column_id(stmt, first + 1);
    out->reporter_id = sdb_column_id(stmt, first + 2);
    out->author_id = sdb_column_id(stmt, first + 3);
    out->reason = sdb16_column_u8(stmt, first + 4);
    out->status = sdb16_column_u8(stmt, first + 5);
    out->action = sdb16_column_u8(stmt, first + 6);
    out->created_at_ms = (int64_t)sqlite3_column_int64(stmt, first + 7);
}

ErrCode sdb_report_brief(ServerDb *db, uint64_t report_id, bool *out_found, SdbReport *out) {
    if (db == NULL || out_found == NULL || out == NULL || !sdb_id_fits(report_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    memset(out, 0, sizeof(*out));
    sqlite3_stmt *stmt = sdb16(db, SDB16_REPORT_BRIEF);
    int rc = sdb16_bind_id(stmt, 1, report_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    if (rc == SQLITE_ROW) {
        *out_found = true;
        out->id = report_id;
        sdb16_read_report(stmt, 0, out);
        rc = SQLITE_DONE;
    }
    return sdb16_finish_rows(db, stmt, rc);
}

ErrCode sdb_visit_reports(ServerDb *db, bool include_resolved, uint64_t after_id, uint32_t limit,
                          SdbReportVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_REPORTS_AFTER);
    int rc = sqlite3_bind_int(stmt, 1, include_resolved ? 1 : 0);
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 2, after_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbReport row = {0};
        row.id = sdb_column_id(stmt, 0);
        sdb16_read_report(stmt, 1, &row);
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
    return sdb16_finish_rows(db, stmt, (rc == SQLITE_OK) ? SQLITE_DONE : rc);
}

ErrCode sdb_resolve_report(ServerDb *db, uint64_t report_id, uint8_t action, uint64_t by_user_id, int64_t now_ms) {
    if (db == NULL || !sdb_id_fits(report_id) || !sdb_id_fits(by_user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_RESOLVE_REPORT);
    int rc = sdb16_bind_id(stmt, 1, report_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 2, (int)action);
    }
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 3, by_user_id);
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
    return sdb16_count(sdb16(db, SDB16_COUNT_OPEN_REPORTS), SQLITE_OK, out_count);
}

// ===========================================================================
// Retention and blob garbage collection
// ===========================================================================

ErrCode sdb_load_retention(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb16_visit_pairs(db, SDB16_LOAD_RETENTION, visit, userdata);
}

ErrCode sdb_set_retention(ServerDb *db, uint64_t channel_id, uint32_t days, bool clear) {
    if (clear) {
        if (db == NULL || !sdb_id_fits(channel_id)) {
            return ERR_INVALID_ARG;
        }
        sqlite3_stmt *stmt = sdb16(db, SDB16_DELETE_RETENTION);
        return sdb_step_write(db, stmt, sdb16_bind_id(stmt, 1, channel_id), NULL);
    }
    return sdb16_write_ids(db, SDB16_SET_RETENTION, channel_id, days);
}

static ErrCode sdb16_read_blob_refs(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, SdbBlobRef *out, size_t cap,
                                    size_t *out_count) {
    *out_count = 0;
    int rc = bind_rc;
    while (rc == SQLITE_OK && *out_count < cap && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const void *sha = sqlite3_column_blob(stmt, 0);
        rc = SQLITE_OK;
        if (sha == NULL || sqlite3_column_bytes(stmt, 0) != (int)ATTACH_SHA256_BYTES) {
            continue;  // The schema CHECKs forbid it; skip rather than trust it.
        }
        memcpy(out[*out_count].sha256, sha, ATTACH_SHA256_BYTES);
        out[*out_count].size = sdb_column_id(stmt, 1);
        (*out_count)++;
    }
    return sdb16_finish_rows(db, stmt, (rc == SQLITE_OK || rc == SQLITE_ROW) ? SQLITE_DONE : rc);
}

ErrCode sdb_channel_blob_shas(ServerDb *db, uint64_t channel_id, SdbBlobRef *out, size_t cap, size_t *out_count) {
    if (db == NULL || out == NULL || out_count == NULL || !sdb_id_fits(channel_id) || cap > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_CHANNEL_BLOB_SHAS);
    int rc = sdb16_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)cap);
    }
    return sdb16_read_blob_refs(db, stmt, rc, out, cap, out_count);
}

ErrCode sdb_delete_channel_blob(ServerDb *db, uint64_t channel_id, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (db == NULL || sha256 == NULL || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_DELETE_CHANNEL_BLOB);
    int rc = sdb16_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_sha(stmt, 2, sha256);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_orphan_blobs(ServerDb *db, int64_t created_before_ms, SdbBlobRef *out, size_t cap, size_t *out_count) {
    if (db == NULL || out == NULL || out_count == NULL || cap > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_ORPHAN_BLOBS);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)created_before_ms);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)cap);
    }
    return sdb16_read_blob_refs(db, stmt, rc, out, cap, out_count);
}

ErrCode sdb_blob_owner_ids(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t *out, size_t cap,
                           size_t *out_count) {
    if (db == NULL || sha256 == NULL || out == NULL || out_count == NULL || cap > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    sqlite3_stmt *stmt = sdb16(db, SDB16_BLOB_OWNERS);
    int rc = sdb16_bind_sha(stmt, 1, sha256);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)cap);
    }
    while (rc == SQLITE_OK && *out_count < cap && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        out[(*out_count)++] = sdb_column_id(stmt, 0);
        rc = SQLITE_OK;
    }
    return sdb16_finish_rows(db, stmt, (rc == SQLITE_OK || rc == SQLITE_ROW) ? SQLITE_DONE : rc);
}

// ===========================================================================
// Information barriers and moderation
// ===========================================================================

ErrCode sdb_load_barriers(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb16_visit_pairs(db, SDB16_LOAD_BARRIERS, visit, userdata);
}

ErrCode sdb_set_barrier(ServerDb *db, uint64_t group_a, uint64_t group_b, bool is_set, int64_t now_ms) {
    if (db == NULL || group_a == 0 || group_a >= group_b || !sdb_id_fits(group_b)) {
        return ERR_INVALID_ARG;
    }
    if (!is_set) {
        return sdb16_write_ids(db, SDB16_CLEAR_BARRIER, group_a, group_b);
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_SET_BARRIER);
    int rc = sdb16_bind_id(stmt, 1, group_a);
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 2, group_b);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_redact_message(ServerDb *db, uint64_t channel_id, uint64_t message_id, uint64_t author_id) {
    if (db == NULL || channel_id == 0 || message_id == 0 || !sdb_id_fits(channel_id) || !sdb_id_fits(message_id) ||
        !sdb_id_fits(author_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb16(db, SDB16_REDACT_MESSAGE);
    int rc = sdb16_bind_id(stmt, 1, message_id);
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 2, channel_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb16_bind_id(stmt, 3, author_id);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_get_user_role(ServerDb *db, uint64_t user_id, bool *out_found, uint8_t *out_role, bool *out_is_disabled) {
    if (db == NULL || out_found == NULL || out_role == NULL || out_is_disabled == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    *out_role = 0;
    *out_is_disabled = true;
    sqlite3_stmt *stmt = sdb16(db, SDB16_GET_USER_ROLE);
    int rc = sdb16_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    if (rc == SQLITE_ROW) {
        *out_found = true;
        *out_role = sdb16_column_u8(stmt, 0);
        *out_is_disabled = sqlite3_column_int(stmt, 1) != 0;
        rc = SQLITE_DONE;
    }
    return sdb16_finish_rows(db, stmt, rc);
}
