#include "enterprise/db_admin.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_ADMIN_SQL[] = {
    {SDB_STMT_LOAD_USER_ADMIN,
     "SELECT id, role, banned_at_ms IS NOT NULL, quota_bytes, COALESCE(sso_subject, ''), created_at_ms"
     " FROM users ORDER BY id;"},
    {SDB_STMT_SET_ROLE,
     "UPDATE users SET role = ?2 WHERE id = ?1;"},
    {SDB_STMT_CLEAR_BANNED,
     "UPDATE users SET banned_at_ms = NULL WHERE id = ?1;"},
    {SDB_STMT_SET_BANNED,
     "UPDATE users SET banned_at_ms = ?2 WHERE id = ?1;"},
    {SDB_STMT_SET_QUOTA,
     "UPDATE users SET quota_bytes = ?2 WHERE id = ?1;"},
    {SDB_STMT_SET_SSO_SUBJECT,
     "UPDATE users SET sso_subject = ?2 WHERE id = ?1;"},
    {SDB_STMT_USER_BY_SSO_SUBJECT,
     "SELECT id FROM users WHERE sso_subject = ?1;"},
    {SDB_STMT_LOAD_CHANNEL_POLICIES,
     "SELECT id, posting_policy FROM channels WHERE posting_policy != 0 ORDER BY id;"},
    {SDB_STMT_SET_POSTING,
     "UPDATE channels SET posting_policy = ?2 WHERE id = ?1;"},
    {SDB_STMT_LOAD_MANAGERS,
     "SELECT channel_id, user_id FROM channel_managers ORDER BY channel_id, user_id;"},
    {SDB_STMT_ADD_MANAGER,
     "INSERT OR IGNORE INTO channel_managers (channel_id, user_id) VALUES (?1, ?2);"},
    {SDB_STMT_REMOVE_MANAGER,
     "DELETE FROM channel_managers WHERE channel_id = ?1 AND user_id = ?2;"},
    {SDB_STMT_LOAD_RETENTION,
     "SELECT channel_id, days FROM retention_rules ORDER BY channel_id;"},
    {SDB_STMT_DELETE_RETENTION,
     "DELETE FROM retention_rules WHERE channel_id = ?1;"},
    {SDB_STMT_SET_RETENTION,
     "INSERT OR REPLACE INTO retention_rules (channel_id, days) VALUES (?1, ?2);"},
    {SDB_STMT_LOAD_BARRIERS,
     "SELECT group_a, group_b FROM info_barriers ORDER BY group_a, group_b;"},
    {SDB_STMT_CLEAR_BARRIER,
     "DELETE FROM info_barriers WHERE group_a = ?1 AND group_b = ?2;"},
    {SDB_STMT_SET_BARRIER,
     "INSERT OR IGNORE INTO info_barriers (group_a, group_b, created_at_ms) VALUES (?1, ?2, ?3);"},
    {SDB_STMT_GET_USER_ROLE,
     "SELECT role, banned_at_ms IS NOT NULL OR deactivated_at_ms IS NOT NULL FROM users WHERE id = ?1;"},
};

const SdbStmtTable SDB_TABLE_ADMIN = {SDB_ADMIN_SQL, sizeof(SDB_ADMIN_SQL) / sizeof(SDB_ADMIN_SQL[0])};

ErrCode sdb_load_user_admin(ServerDb *db, SdbUserAdminVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_USER_ADMIN);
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
    return sdb_finish_rows(db, stmt, rc);
}

ErrCode sdb_set_user_role(ServerDb *db, uint64_t user_id, uint8_t role) {
    return sdb_write_ids(db, SDB_STMT_SET_ROLE, user_id, role);
}

ErrCode sdb_set_user_banned(ServerDb *db, uint64_t user_id, int64_t banned_at_ms) {
    if (banned_at_ms <= 0) {
        if (db == NULL || !sdb_id_fits(user_id)) {
            return ERR_INVALID_ARG;
        }
        sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_CLEAR_BANNED);
        return sdb_step_write(db, stmt, sdb_bind_id(stmt, 1, user_id), NULL);
    }
    return sdb_write_ids(db, SDB_STMT_SET_BANNED, user_id, (uint64_t)banned_at_ms);
}

ErrCode sdb_set_user_quota(ServerDb *db, uint64_t user_id, uint64_t quota_bytes) {
    return sdb_write_ids(db, SDB_STMT_SET_QUOTA, user_id, quota_bytes);
}

ErrCode sdb_set_user_sso_subject(ServerDb *db, uint64_t user_id, StrSlice subject) {
    if (db == NULL || !sdb_id_fits(user_id) || subject.len == 0 || subject.len > SDB_MAX_SSO_SUBJECT_BYTES) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_SSO_SUBJECT);
    int rc = sdb_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 2, subject);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_find_user_by_sso_subject(ServerDb *db, StrSlice subject, bool *out_found, uint64_t *out_user_id) {
    if (db == NULL || out_found == NULL || out_user_id == NULL || subject.len > SDB_MAX_SSO_SUBJECT_BYTES) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    *out_user_id = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_USER_BY_SSO_SUBJECT);
    int rc = sdb_bind_text(stmt, 1, subject);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    if (rc == SQLITE_ROW) {
        *out_found = true;
        *out_user_id = sdb_column_id(stmt, 0);
        rc = SQLITE_DONE;
    }
    return sdb_finish_rows(db, stmt, rc);
}

ErrCode sdb_load_channel_policies(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb_visit_pairs(db, SDB_STMT_LOAD_CHANNEL_POLICIES, visit, userdata);
}

ErrCode sdb_set_channel_posting(ServerDb *db, uint64_t channel_id, uint8_t policy) {
    return sdb_write_ids(db, SDB_STMT_SET_POSTING, channel_id, policy);
}

ErrCode sdb_load_channel_managers(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb_visit_pairs(db, SDB_STMT_LOAD_MANAGERS, visit, userdata);
}

ErrCode sdb_set_channel_manager(ServerDb *db, uint64_t channel_id, uint64_t user_id, bool is_manager) {
    return sdb_write_ids(db, is_manager ? SDB_STMT_ADD_MANAGER : SDB_STMT_REMOVE_MANAGER, channel_id, user_id);
}

ErrCode sdb_load_retention(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb_visit_pairs(db, SDB_STMT_LOAD_RETENTION, visit, userdata);
}

ErrCode sdb_set_retention(ServerDb *db, uint64_t channel_id, uint32_t days, bool clear) {
    if (clear) {
        if (db == NULL || !sdb_id_fits(channel_id)) {
            return ERR_INVALID_ARG;
        }
        sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_RETENTION);
        return sdb_step_write(db, stmt, sdb_bind_id(stmt, 1, channel_id), NULL);
    }
    return sdb_write_ids(db, SDB_STMT_SET_RETENTION, channel_id, days);
}

ErrCode sdb_load_barriers(ServerDb *db, SdbIdPairVisitor visit, void *userdata) {
    return sdb_visit_pairs(db, SDB_STMT_LOAD_BARRIERS, visit, userdata);
}

ErrCode sdb_set_barrier(ServerDb *db, uint64_t group_a, uint64_t group_b, bool is_set, int64_t now_ms) {
    if (db == NULL || group_a == 0 || group_a >= group_b || !sdb_id_fits(group_b)) {
        return ERR_INVALID_ARG;
    }
    if (!is_set) {
        return sdb_write_ids(db, SDB_STMT_CLEAR_BARRIER, group_a, group_b);
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_BARRIER);
    int rc = sdb_bind_id(stmt, 1, group_a);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, group_b);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now_ms);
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
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_GET_USER_ROLE);
    int rc = sdb_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
    }
    if (rc == SQLITE_ROW) {
        *out_found = true;
        *out_role = sdb_column_u8(stmt, 0);
        *out_is_disabled = sqlite3_column_int(stmt, 1) != 0;
        rc = SQLITE_DONE;
    }
    return sdb_finish_rows(db, stmt, rc);
}
