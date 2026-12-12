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
        DB_STMT_DELETE_CHANNEL_SENDER_KEYS, DB_STMT_DELETE_CHANNEL_DRAFTS, DB_STMT_DELETE_CHANNEL_OUTBOX,
        DB_STMT_DELETE_CHANNEL_FOLLOWS, DB_STMT_DELETE_CHANNEL,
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

// Part 18: Structured Power Search (static SQL literals + bound parameters only).
static const char *const SQL_SEARCH_FTS_RELEVANCE =
    "SELECT m.id, m.channel_id, m.author_id, COALESCE(u.name, ''), m.body, m.sent_at_ms,"
    "       m.att_sha, m.att_size, m.att_kind, m.att_width, m.att_height, m.att_duration_ms, m.att_name"
    "  FROM messages_fts f"
    "  JOIN messages m ON m.id = f.rowid"
    "  LEFT JOIN users u ON u.id = m.author_id"
    "  LEFT JOIN channels c ON c.id = m.channel_id"
    " WHERE messages_fts MATCH ?1"
    "   AND m.is_deleted = 0"
    "   AND (?2 = '' OR LOWER(COALESCE(u.name, '')) = LOWER(?2))"
    "   AND (?3 = '' OR LOWER(COALESCE(c.name, '')) = LOWER(?3))"
    "   AND (?4 = 0 OR m.sent_at_ms < ?5)"
    "   AND (?6 = 0 OR m.sent_at_ms >= ?7)"
    "   AND (?8 = 0 OR m.body LIKE '%http://%' OR m.body LIKE '%https://%')"
    "   AND (?9 = 0 OR m.att_sha IS NOT NULL)"
    "   AND (?10 = 0 OR EXISTS (SELECT 1 FROM reactions r WHERE r.message_id = m.id AND r.is_active = 1))"
    "   AND (?11 = 0 OR EXISTS (SELECT 1 FROM pins p WHERE p.message_id = m.id))"
    "   AND (?12 < 0 OR m.att_kind = ?12)"
    " ORDER BY bm25(messages_fts), m.sent_at_ms DESC"
    " LIMIT ?13;";

static const char *const SQL_SEARCH_FTS_RECENT =
    "SELECT m.id, m.channel_id, m.author_id, COALESCE(u.name, ''), m.body, m.sent_at_ms,"
    "       m.att_sha, m.att_size, m.att_kind, m.att_width, m.att_height, m.att_duration_ms, m.att_name"
    "  FROM messages_fts f"
    "  JOIN messages m ON m.id = f.rowid"
    "  LEFT JOIN users u ON u.id = m.author_id"
    "  LEFT JOIN channels c ON c.id = m.channel_id"
    " WHERE messages_fts MATCH ?1"
    "   AND m.is_deleted = 0"
    "   AND (?2 = '' OR LOWER(COALESCE(u.name, '')) = LOWER(?2))"
    "   AND (?3 = '' OR LOWER(COALESCE(c.name, '')) = LOWER(?3))"
    "   AND (?4 = 0 OR m.sent_at_ms < ?5)"
    "   AND (?6 = 0 OR m.sent_at_ms >= ?7)"
    "   AND (?8 = 0 OR m.body LIKE '%http://%' OR m.body LIKE '%https://%')"
    "   AND (?9 = 0 OR m.att_sha IS NOT NULL)"
    "   AND (?10 = 0 OR EXISTS (SELECT 1 FROM reactions r WHERE r.message_id = m.id AND r.is_active = 1))"
    "   AND (?11 = 0 OR EXISTS (SELECT 1 FROM pins p WHERE p.message_id = m.id))"
    "   AND (?12 < 0 OR m.att_kind = ?12)"
    " ORDER BY m.sent_at_ms DESC, m.id DESC"
    " LIMIT ?13;";

static const char *const SQL_SEARCH_FILTER_ONLY =
    "SELECT m.id, m.channel_id, m.author_id, COALESCE(u.name, ''), m.body, m.sent_at_ms,"
    "       m.att_sha, m.att_size, m.att_kind, m.att_width, m.att_height, m.att_duration_ms, m.att_name"
    "  FROM messages m"
    "  LEFT JOIN users u ON u.id = m.author_id"
    "  LEFT JOIN channels c ON c.id = m.channel_id"
    " WHERE m.is_deleted = 0"
    "   AND (?1 = '' OR 1 = 1)"
    "   AND (?2 = '' OR LOWER(COALESCE(u.name, '')) = LOWER(?2))"
    "   AND (?3 = '' OR LOWER(COALESCE(c.name, '')) = LOWER(?3))"
    "   AND (?4 = 0 OR m.sent_at_ms < ?5)"
    "   AND (?6 = 0 OR m.sent_at_ms >= ?7)"
    "   AND (?8 = 0 OR m.body LIKE '%http://%' OR m.body LIKE '%https://%')"
    "   AND (?9 = 0 OR m.att_sha IS NOT NULL)"
    "   AND (?10 = 0 OR EXISTS (SELECT 1 FROM reactions r WHERE r.message_id = m.id AND r.is_active = 1))"
    "   AND (?11 = 0 OR EXISTS (SELECT 1 FROM pins p WHERE p.message_id = m.id))"
    "   AND (?12 < 0 OR m.att_kind = ?12)"
    " ORDER BY m.sent_at_ms DESC, m.id DESC"
    " LIMIT ?13;";

static bool db_read_structured_row(sqlite3_stmt *stmt, DbMessage *out) {
    if (!db_read_search_row(stmt, out)) {
        return false;
    }
    const void *sha = sqlite3_column_blob(stmt, 6);
    if (sha != NULL && sqlite3_column_bytes(stmt, 6) == (int)ATTACH_SHA256_BYTES) {
        Attachment att = {0};
        memcpy(att.sha256, sha, ATTACH_SHA256_BYTES);
        att.size = (uint64_t)sqlite3_column_int64(stmt, 7);
        int kind = sqlite3_column_int(stmt, 8);
        att.width = (uint16_t)sqlite3_column_int(stmt, 9);
        att.height = (uint16_t)sqlite3_column_int(stmt, 10);
        att.duration_ms = (uint32_t)sqlite3_column_int64(stmt, 11);
        StrSlice name = db_column_text(stmt, 12);
        if (attach_kind_is_valid((uint8_t)kind) && attachment_set_name(&att, name)) {
            att.kind = (AttachKind)kind;
            if (attachment_is_valid(&att)) {
                out->has_attachment = true;
                out->attachment = att;
            }
        }
    }
    return true;
}

static ErrCode db_run_structured_query(DbContext *db, const SearchQuery *q, uint32_t limit,
                                       DbMessageVisitor visit, void *userdata) {
    const char *sql = SQL_SEARCH_FILTER_ONLY;
    if (q->has_text) {
        sql = (q->sort == SEARCH_SORT_RECENT) ? SQL_SEARCH_FTS_RECENT : SQL_SEARCH_FTS_RELEVANCE;
    }
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db->handle, sql, -1, &stmt, NULL) != SQLITE_OK) {
        LOG_WARN("structured search prepare failed: %s", sqlite3_errmsg(db->handle));
        return ERR_DB;
    }
    uint32_t capped = (limit > DB_SEARCH_MAX_RESULTS) ? DB_SEARCH_MAX_RESULTS : limit;
    const char *fts = q->has_text ? q->fts_expr : "";
    const char *from = q->has_from ? q->from_user : "";
    const char *in_ch = q->has_in ? q->in_channel : "";
    ErrCode err = ERR_OK;
    if (sqlite3_bind_text(stmt, 1, fts, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_text(stmt, 2, from, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_text(stmt, 3, in_ch, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 4, q->has_before ? 1 : 0) != SQLITE_OK ||
        sqlite3_bind_int64(stmt, 5, q->before_ms) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 6, q->has_after ? 1 : 0) != SQLITE_OK ||
        sqlite3_bind_int64(stmt, 7, q->after_ms) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 8, q->has_link ? 1 : 0) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 9, q->has_file ? 1 : 0) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 10, q->has_reaction ? 1 : 0) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 11, q->is_pinned ? 1 : 0) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 12, (int)q->file_kind_filter) != SQLITE_OK ||
        sqlite3_bind_int64(stmt, 13, (sqlite3_int64)capped) != SQLITE_OK) {
        err = ERR_DB;
    }
    int rc = SQLITE_DONE;
    while (err == ERR_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbMessage msg = {0};
        if (db_read_structured_row(stmt, &msg)) {
            visit(&msg, userdata);
        }
    }
    sqlite3_finalize(stmt);
    if (err == ERR_OK && rc != SQLITE_DONE) {
        LOG_WARN("structured search failed: %s", sqlite3_errmsg(db->handle));
        err = ERR_DB;
    }
    return err;
}

ErrCode db_search_messages_structured(DbContext *db, const SearchQuery *query, uint32_t limit,
                                      DbMessageVisitor visit, void *userdata) {
    if (db == NULL || query == NULL || visit == NULL || limit == 0) {
        return ERR_INVALID_ARG;
    }
    return db_run_structured_query(db, query, limit, visit, userdata);
}

ErrCode db_list_files(DbContext *db, const SearchQuery *filter, uint32_t limit,
                      DbMessageVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || limit == 0) {
        return ERR_INVALID_ARG;
    }
    SearchQuery q = {0};
    q.file_kind_filter = -1;
    if (filter != NULL) {
        q = *filter;
    }
    q.has_file = true;
    q.sort = SEARCH_SORT_RECENT;
    return db_run_structured_query(db, &q, limit, visit, userdata);
}

// ===========================================================================
// Part 12: threads, edit/delete, drafts, and offline outbox
// ===========================================================================

ErrCode db_edit_message(DbContext *db, uint64_t message_id, uint64_t author_id, StrSlice new_body,
                        int64_t edited_at_ms, bool *out_updated) {
    if (db == NULL || message_id == 0 || author_id == 0 ||
        !db_text_is_sane(new_body, DB_MAX_BODY_BYTES, false)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_EDIT_MESSAGE);
    ErrCode err = db_bind_id(stmt, 1, message_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, author_id);
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 3, new_body);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 4, edited_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    return db_step_write(db, stmt, err, out_updated);
}

ErrCode db_get_message_info(DbContext *db, uint64_t message_id, bool *out_found,
                            uint64_t *out_author_id, uint64_t *out_parent_id, bool *out_deleted) {
    if (db == NULL || message_id == 0 || out_found == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_GET_MESSAGE_INFO);
    ErrCode err = db_bind_id(stmt, 1, message_id);
    if (err != ERR_OK) {
        return err;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *out_found = true;
        if (out_author_id != NULL) {
            *out_author_id = db_column_id(stmt, 0);
        }
        if (out_parent_id != NULL) {
            *out_parent_id = db_column_id(stmt, 1);
        }
        if (out_deleted != NULL) {
            *out_deleted = sqlite3_column_int(stmt, 2) != 0;
        }
        sqlite3_reset(stmt);
        return ERR_OK;
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_delete_message(DbContext *db, uint64_t message_id, uint64_t author_id, bool *out_deleted) {
    if (db == NULL || message_id == 0 || author_id == 0) {
        return ERR_INVALID_ARG;
    }
    bool found = false;
    uint64_t stored_author = 0;
    uint64_t parent_id = 0;
    bool already_deleted = false;
    ErrCode err = db_get_message_info(db, message_id, &found, &stored_author, &parent_id,
                                      &already_deleted);
    if (err != ERR_OK) {
        return err;
    }
    if (!found || stored_author != author_id) {
        if (out_deleted != NULL) {
            *out_deleted = false;
        }
        return ERR_OK;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_MESSAGE);
    err = db_bind_id(stmt, 1, message_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, author_id);
    }
    bool changed = false;
    err = db_step_write(db, stmt, err, &changed);
    if (err == ERR_OK && changed && !already_deleted && parent_id != 0) {
        sqlite3_stmt *dec = db_stmt(db, DB_STMT_DEC_PARENT_REPLY);
        err = db_step_write(db, dec, db_bind_id(dec, 1, parent_id), NULL);
    }
    if (out_deleted != NULL) {
        *out_deleted = changed;
    }
    return err;
}

ErrCode db_load_thread_replies(DbContext *db, uint64_t channel_id, uint64_t parent_id,
                               uint32_t limit, DbMessageVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || channel_id == 0 || parent_id == 0 || limit == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_THREAD_REPLIES);
    ErrCode err = db_bind_id(stmt, 1, channel_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, parent_id);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err != ERR_OK) {
        return err;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        db_visit_message_row(stmt, channel_id, visit, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_load_threads(DbContext *db, uint64_t self_user_id, uint32_t limit,
                        DbMessageVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || self_user_id == 0 || limit == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_THREADS);
    ErrCode err = db_bind_id(stmt, 1, self_user_id);
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 2, (sqlite3_int64)limit) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err != ERR_OK) {
        return err;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        db_visit_message_row(stmt, 0u, visit, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_follow_thread(DbContext *db, uint64_t channel_id, uint64_t parent_id, bool follow) {
    if (db == NULL || channel_id == 0 || parent_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, follow ? DB_STMT_FOLLOW_THREAD : DB_STMT_UNFOLLOW_THREAD);
    return db_step_write(db, stmt, db_bind_pair(stmt, channel_id, parent_id), NULL);
}

ErrCode db_save_draft(DbContext *db, uint64_t channel_id, uint64_t parent_id, StrSlice body,
                      int64_t updated_at_ms) {
    if (db == NULL || channel_id == 0 || !db_text_is_sane(body, DB_MAX_BODY_BYTES, true)) {
        return ERR_INVALID_ARG;
    }
    if (body.len == 0) {
        sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_DRAFT);
        return db_step_write(db, stmt, db_bind_pair(stmt, channel_id, parent_id), NULL);
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SAVE_DRAFT);
    ErrCode err = db_bind_pair(stmt, channel_id, parent_id);
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 3, body);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 4, updated_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_load_drafts(DbContext *db, DbDraftVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_DRAFTS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbDraft d = {
            .channel_id = db_column_id(stmt, 0),
            .parent_id = db_column_id(stmt, 1),
            .body = db_column_text(stmt, 2),
            .updated_at_ms = sqlite3_column_int64(stmt, 3),
        };
        if (d.channel_id != 0 && db_text_is_sane(d.body, DB_MAX_BODY_BYTES, false)) {
            visit(&d, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_outbox_enqueue(DbContext *db, const DbOutboxItem *item, uint64_t *out_id) {
    if (db == NULL || item == NULL || item->channel_id == 0 || item->client_nonce == 0 ||
        !db_text_is_sane(item->body, DB_MAX_BODY_BYTES, true)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_OUTBOX_ENQUEUE);
    ErrCode err = db_bind_id(stmt, 1, item->channel_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, item->parent_id);
    }
    if (err == ERR_OK && (sqlite3_bind_int(stmt, 3, item->broadcast_to_channel ? 1 : 0) != SQLITE_OK ||
                          sqlite3_bind_int(stmt, 4, (int)item->msg_kind) != SQLITE_OK)) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 5, item->target_message_id);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 6, item->client_nonce);
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 7, item->body);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 8, item->created_at_ms) != SQLITE_OK) {
        err = ERR_DB;
    }
    err = db_step_write(db, stmt, err, NULL);
    if (err == ERR_OK && out_id != NULL) {
        sqlite3_int64 rowid = sqlite3_last_insert_rowid(db->handle);
        *out_id = (rowid > 0) ? (uint64_t)rowid : 0u;
    }
    return err;
}

ErrCode db_outbox_load(DbContext *db, DbOutboxVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_OUTBOX_LOAD);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        int kind = sqlite3_column_int(stmt, 4);
        DbOutboxItem item = {
            .id = db_column_id(stmt, 0),
            .channel_id = db_column_id(stmt, 1),
            .parent_id = db_column_id(stmt, 2),
            .broadcast_to_channel = sqlite3_column_int(stmt, 3) != 0,
            .msg_kind = (kind >= 0 && kind <= 255) ? (uint8_t)kind : 0u,
            .target_message_id = db_column_id(stmt, 5),
            .client_nonce = db_column_id(stmt, 6),
            .body = db_column_text(stmt, 7),
            .created_at_ms = sqlite3_column_int64(stmt, 8),
        };
        if (item.id != 0 && item.channel_id != 0 && item.client_nonce != 0 &&
            db_text_is_sane(item.body, DB_MAX_BODY_BYTES, true)) {
            visit(&item, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_outbox_remove(DbContext *db, uint64_t client_nonce) {
    if (db == NULL || client_nonce == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_OUTBOX_REMOVE);
    return db_step_write(db, stmt, db_bind_id(stmt, 1, client_nonce), NULL);
}
