#include <string.h>

#include "core/log.h"
#include "db/db.h"
#include "db/db_internal.h"

// Part 10: group-channel bookkeeping (membership removal, Sender Keys
// receiver chains) and local full-text search.

// Worst case per input byte: a one-byte word of `"` becomes `""""` plus a
// separator; four bytes out per byte in, plus the final `*` and NUL.
#define DB_SEARCH_EXPR_CAP (4u * DB_SEARCH_MAX_QUERY + 16u)

// ===========================================================================
// Membership
// ===========================================================================

static ErrCode db_run_channel_stmt(DbContext *db, DbStmt which, uint64_t channel_id) {
    sqlite3_stmt *stmt = db_stmt(db, which);
    return db_step_write(db, stmt, db_bind_id(stmt, 1, channel_id), NULL);
}

ErrCode db_delete_channel(DbContext *db, uint64_t channel_id) {
    if (db == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    // Children first; the messages delete also empties the FTS index (trigger).
    static const DbStmt steps[] = {
        DB_STMT_DELETE_CHANNEL_REACTIONS, DB_STMT_DELETE_CHANNEL_MESSAGES, DB_STMT_DELETE_CHANNEL_MEMBERS,
        DB_STMT_DELETE_CHANNEL_SENDER_KEYS, DB_STMT_DELETE_CHANNEL,
    };
    ErrCode err = ERR_OK;
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]) && err == ERR_OK; i++) {
        err = db_run_channel_stmt(db, steps[i], channel_id);
    }
    return err;
}

static ErrCode db_bind_pair(sqlite3_stmt *stmt, uint64_t channel_id, uint64_t user_id) {
    ErrCode err = db_bind_id(stmt, 1, channel_id);
    return (err == ERR_OK) ? db_bind_id(stmt, 2, user_id) : err;
}

ErrCode db_delete_member(DbContext *db, uint64_t channel_id, uint64_t user_id) {
    if (db == NULL || channel_id == 0 || user_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_MEMBER);
    ErrCode err = db_step_write(db, stmt, db_bind_pair(stmt, channel_id, user_id), NULL);
    if (err == ERR_OK) {
        err = db_delete_sender_keys(db, channel_id, user_id);
    }
    return err;
}

// ===========================================================================
// Sender Keys receiver chains
// ===========================================================================

static bool db_sender_key_is_sane(const DbSenderKey *key) {
    return key->channel_id != 0 && key->sender_id != 0 && key->epoch != 0 && db_id_fits(key->channel_id) &&
           db_id_fits(key->sender_id);
}

static ErrCode db_bind_sender_key(sqlite3_stmt *stmt, const DbSenderKey *key, int64_t installed_at_ms) {
    ErrCode err = db_bind_pair(stmt, key->channel_id, key->sender_id);
    if (err == ERR_OK && (sqlite3_bind_int64(stmt, 3, (sqlite3_int64)key->epoch) != SQLITE_OK ||
                          sqlite3_bind_int64(stmt, 4, (sqlite3_int64)key->iteration) != SQLITE_OK ||
                          sqlite3_bind_int64(stmt, 6, installed_at_ms) != SQLITE_OK)) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_optional_blob(stmt, 5, true, key->chain_key, sizeof(key->chain_key));
    }
    return err;
}

ErrCode db_save_sender_key(DbContext *db, const DbSenderKey *key, int64_t installed_at_ms) {
    if (db == NULL || key == NULL || !db_sender_key_is_sane(key)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SAVE_SENDER_KEY);
    ErrCode err = db_step_write(db, stmt, db_bind_sender_key(stmt, key, installed_at_ms), NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = db_stmt(db, DB_STMT_PRUNE_SENDER_KEYS);
    err = db_bind_pair(stmt, key->channel_id, key->sender_id);
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 3, (sqlite3_int64)DB_SENDER_KEEP_EPOCHS) != SQLITE_OK) {
        err = ERR_DB;
    }
    return db_step_write(db, stmt, err, NULL);
}

// Rows come from a file outside our control: anything malformed is skipped.
static bool db_read_sender_key(sqlite3_stmt *stmt, DbSenderKey *out) {
    sqlite3_int64 epoch = sqlite3_column_int64(stmt, 2);
    sqlite3_int64 iteration = sqlite3_column_int64(stmt, 3);
    const void *chain = sqlite3_column_blob(stmt, 4);
    if (epoch <= 0 || epoch > (sqlite3_int64)UINT32_MAX || iteration < 0 ||
        iteration > (sqlite3_int64)UINT32_MAX || chain == NULL ||
        sqlite3_column_bytes(stmt, 4) != (int)DB_SENDER_CHAIN_BYTES) {
        return false;
    }
    out->channel_id = db_column_id(stmt, 0);
    out->sender_id = db_column_id(stmt, 1);
    out->epoch = (uint32_t)epoch;
    out->iteration = (uint32_t)iteration;
    memcpy(out->chain_key, chain, DB_SENDER_CHAIN_BYTES);
    return db_sender_key_is_sane(out);
}

ErrCode db_load_sender_keys(DbContext *db, DbSenderKeyVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_SENDER_KEYS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbSenderKey key = {0};
        if (db_read_sender_key(stmt, &key)) {
            visit(&key, userdata);
        }
        memset(&key, 0, sizeof(key));
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_delete_sender_keys(DbContext *db, uint64_t channel_id, uint64_t sender_id) {
    if (db == NULL || channel_id == 0 || sender_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_SENDER_KEYS);
    return db_step_write(db, stmt, db_bind_pair(stmt, channel_id, sender_id), NULL);
}

// ===========================================================================
// Search
// ===========================================================================

static bool db_search_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// Appends `"word"`, doubling any `"` inside (FTS5 string escaping), so user
// text is only ever a quoted token and never an operator (AND, NEAR, col:).
static bool db_search_append_word(char *out, size_t cap, size_t *at, StrSlice word) {
    if (*at + 2u * word.len + 4u >= cap) {
        return false;
    }
    out[(*at)++] = '"';
    for (size_t i = 0; i < word.len; i++) {
        if (word.ptr[i] == '"') {
            out[(*at)++] = '"';
        }
        out[(*at)++] = word.ptr[i];
    }
    out[(*at)++] = '"';
    out[(*at)++] = ' ';
    return true;
}

// "fast red ca" -> `"fast" "red" "ca"*`: every word must appear (implicit
// AND), the last as a prefix so results follow the typing.
static ErrCode db_search_build_expr(StrSlice query, char *out, size_t cap) {
    size_t at = 0;
    size_t words = 0;
    size_t i = 0;
    while (i < query.len) {
        while (i < query.len && db_search_is_space(query.ptr[i])) {
            i++;
        }
        size_t start = i;
        while (i < query.len && !db_search_is_space(query.ptr[i])) {
            i++;
        }
        if (i > start) {
            if (!db_search_append_word(out, cap, &at, str_make(query.ptr + start, i - start))) {
                return ERR_INVALID_ARG;
            }
            words++;
        }
    }
    if (words == 0) {
        return ERR_INVALID_ARG;
    }
    out[at - 1u] = '*';  // Replaces the trailing separator.
    out[at] = '\0';
    return ERR_OK;
}

static bool db_read_search_row(sqlite3_stmt *stmt, DbMessage *out) {
    out->id = db_column_id(stmt, 0);
    out->channel_id = db_column_id(stmt, 1);
    out->author_id = db_column_id(stmt, 2);
    out->author_name = db_column_text(stmt, 3);
    out->body = db_column_text(stmt, 4);
    out->sent_at_ms = sqlite3_column_int64(stmt, 5);
    return out->id != 0 && out->channel_id != 0 && db_text_is_sane(out->author_name, DB_MAX_NAME_BYTES, true) &&
           db_text_is_sane(out->body, DB_MAX_BODY_BYTES, true);
}

static ErrCode db_search_bind(sqlite3_stmt *stmt, const char *expr, uint32_t limit) {
    if (sqlite3_bind_text(stmt, 1, expr, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_int64(stmt, 2, (sqlite3_int64)limit) != SQLITE_OK) {
        return ERR_DB;
    }
    return ERR_OK;
}

ErrCode db_search_messages(DbContext *db, StrSlice query, uint32_t limit, DbMessageVisitor visit,
                           void *userdata) {
    if (db == NULL || visit == NULL || query.ptr == NULL || query.len == 0 ||
        query.len > DB_SEARCH_MAX_QUERY || !utf8_is_valid(query.ptr, query.len) || limit == 0) {
        return ERR_INVALID_ARG;
    }
    char expr[DB_SEARCH_EXPR_CAP];
    ErrCode err = db_search_build_expr(query, expr, sizeof(expr));
    if (err != ERR_OK) {
        return err;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SEARCH);
    uint32_t capped = (limit > DB_SEARCH_MAX_RESULTS) ? DB_SEARCH_MAX_RESULTS : limit;
    err = db_search_bind(stmt, expr, capped);
    int rc = SQLITE_DONE;
    while (err == ERR_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbMessage msg = {0};
        if (db_read_search_row(stmt, &msg)) {
            visit(&msg, userdata);
        }
    }
    sqlite3_reset(stmt);
    if (err == ERR_OK && rc != SQLITE_DONE) {
        LOG_WARN("search failed: %s", sqlite3_errmsg(db->handle));
        err = ERR_DB;
    }
    return err;
}
