#include "core/log.h"
#include "db/db.h"
#include "db/db_internal.h"

StrSlice db_file_path(const DbContext *db) {
    const char *path = (db != NULL) ? sqlite3_db_filename(db->handle, "main") : NULL;
    return (path != NULL) ? str_from_cstr(path) : str_make("", 0);
}

ErrCode db_get_generation(DbContext *db, uint64_t *out_generation) {
    if (db == NULL || out_generation == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_generation = 0;
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_GET_GENERATION);
    if (stmt == NULL) {
        return ERR_DB;
    }
    ErrCode err = ERR_DB;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        *out_generation = db_column_id(stmt, 0);
        err = ERR_OK;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode db_is_older_copy(DbContext *db, uint64_t expected_generation, bool *out_is_older) {
    if (db == NULL || out_is_older == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_is_older = false;
    if (db->origin == DB_ORIGIN_CREATED) {
        return ERR_OK;
    }
    if (db->origin == DB_ORIGIN_PLAINTEXT) {
        *out_is_older = true;
        return ERR_OK;
    }
    uint64_t generation = 0;
    ErrCode err = db_get_generation(db, &generation);
    if (err == ERR_OK) {
        *out_is_older = generation < expected_generation;
    }
    return err;
}

static ErrCode db_guard_write_next(DbContext *db, uint64_t min_generation, uint64_t *out_next) {
    uint64_t current = 0;
    ErrCode err = db_get_generation(db, &current);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t base = (current > min_generation) ? current : min_generation;
    if (base >= (uint64_t)INT64_MAX) {
        return ERR_LIMIT_REACHED;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SET_GENERATION);
    if (stmt == NULL) {
        return ERR_DB;
    }
    bool has_changed = false;
    err = db_step_write(db, stmt, db_bind_id(stmt, 1, base + 1u), &has_changed);
    if (err == ERR_OK && !has_changed) {
        err = ERR_DB;
    }
    *out_next = base + 1u;
    return err;
}

static ErrCode db_guard_commit_next(DbContext *db, uint64_t min_generation, uint64_t *out_next) {
    ErrCode err = db_exec(db, "BEGIN IMMEDIATE;");
    if (err != ERR_OK) {
        return err;
    }
    err = db_guard_write_next(db, min_generation, out_next);
    if (err == ERR_OK) {
        err = db_commit(db);
    }
    if (err != ERR_OK) {
        db_exec(db, "ROLLBACK;");
    }
    return err;
}

ErrCode db_advance_generation(DbContext *db, uint64_t min_generation, uint64_t *out_generation) {
    if (db == NULL || out_generation == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_generation = 0;
    uint64_t next = 0;
    ErrCode err = db_exec(db, "PRAGMA synchronous = FULL; PRAGMA fullfsync = ON;");
    if (err == ERR_OK) {
        err = db_guard_commit_next(db, min_generation, &next);
    }
    if (db_exec(db, "PRAGMA fullfsync = OFF; PRAGMA synchronous = NORMAL;") != ERR_OK) {
        LOG_WARN("could not restore the database sync mode");
    }
    if (err == ERR_OK) {
        *out_generation = next;
    }
    return err;
}
