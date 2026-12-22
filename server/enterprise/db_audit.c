#include "enterprise/db_audit.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_AUDIT_SQL[] = {
    {SDB_STMT_AUDIT_LAST,
     "SELECT id, hash FROM audit_logs ORDER BY id DESC LIMIT 1;"},
    {SDB_STMT_AUDIT_INSERT,
     "INSERT INTO audit_logs (id, at_ms, actor_id, action, target_kind, target_id, detail, prev_hash, hash)"
     " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9);"},
    {SDB_STMT_AUDIT_AFTER,
     "SELECT id, at_ms, actor_id, action, target_kind, target_id, detail, prev_hash, hash"
     " FROM audit_logs WHERE id > ?1 ORDER BY id LIMIT ?2;"},
    {SDB_STMT_AUDIT_BEFORE,
     "SELECT id, at_ms, actor_id, action, target_kind, target_id, detail, prev_hash, hash"
     " FROM audit_logs WHERE (?1 = 0 OR id < ?1) ORDER BY id DESC LIMIT ?2;"},
};

const SdbStmtTable SDB_TABLE_AUDIT = {SDB_AUDIT_SQL, sizeof(SDB_AUDIT_SQL) / sizeof(SDB_AUDIT_SQL[0])};

static int sdb_bind_audit(sqlite3_stmt *stmt, const SdbAuditRow *row) {
    int rc = sdb_bind_id(stmt, 1, row->id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)row->at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 3, row->actor_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 4, (int)row->action);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 5, (int)row->target_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 6, row->target_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 7, row->detail);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 8, row->prev_hash, SDB_AUDIT_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 9, row->hash, SDB_AUDIT_HASH_BYTES, SQLITE_TRANSIENT);
    }
    return rc;
}

static ErrCode sdb_visit_audit(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, SdbAuditVisitor visit,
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
            (void)sdb_copy_hash(stmt, 7, row.prev_hash);
            (void)sdb_copy_hash(stmt, 8, row.hash);
            if (!visit(&row, userdata)) {
                rc = SQLITE_DONE;
                break;
            }
        }
    }
    return sdb_finish_rows(db, stmt, rc);
}

ErrCode sdb_audit_last(ServerDb *db, bool *out_found, uint64_t *out_id, uint8_t out_hash[SDB_AUDIT_HASH_BYTES]) {
    if (db == NULL || out_found == NULL || out_id == NULL || out_hash == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    *out_id = 0;
    memset(out_hash, 0, SDB_AUDIT_HASH_BYTES);
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_AUDIT_LAST);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *out_found = true;
        *out_id = sdb_column_id(stmt, 0);
        if (!sdb_copy_hash(stmt, 1, out_hash)) {
            sqlite3_reset(stmt);
            return ERR_INTEGRITY;
        }
        rc = SQLITE_DONE;
    }
    return sdb_finish_rows(db, stmt, rc);
}

ErrCode sdb_audit_insert(ServerDb *db, const SdbAuditRow *row) {
    if (db == NULL || row == NULL || row->id == 0 || !sdb_id_fits(row->id) || !sdb_id_fits(row->actor_id) ||
        !sdb_id_fits(row->target_id) || row->detail.len > SDB_MAX_AUDIT_DETAIL_BYTES) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_AUDIT_INSERT);
    return sdb_step_write(db, stmt, sdb_bind_audit(stmt, row), NULL);
}

ErrCode sdb_audit_visit_after(ServerDb *db, uint64_t after_id, uint32_t limit, SdbAuditVisitor visit,
                              void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_AUDIT_AFTER);
    int rc = sdb_bind_id(stmt, 1, after_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)limit);
    }
    return sdb_visit_audit(db, stmt, rc, visit, userdata);
}

ErrCode sdb_audit_visit_before(ServerDb *db, uint64_t before_id, uint32_t limit, SdbAuditVisitor visit,
                               void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(before_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_AUDIT_BEFORE);
    int rc = sdb_bind_id(stmt, 1, before_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)limit);
    }
    return sdb_visit_audit(db, stmt, rc, visit, userdata);
}
