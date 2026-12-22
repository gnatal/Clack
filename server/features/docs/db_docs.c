#include "features/docs/db_docs.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_DOCS_SQL[] = {
    {SDB_STMT_DOC_INFO,
     "SELECT doc_kind, op_count FROM docs WHERE channel_id = ?1 AND doc_id = ?2;"},
    {SDB_STMT_INSERT_DOC,
     "INSERT INTO docs (channel_id, doc_id, doc_kind, creator_id, created_at_ms) VALUES (?1, ?2, ?3, ?4, ?5);"},
    {SDB_STMT_BUMP_DOC_OPS,
     "UPDATE docs SET op_count = op_count + 1 WHERE channel_id = ?1 AND doc_id = ?2;"},
    {SDB_STMT_INSERT_DOC_OP,
     "INSERT INTO doc_ops (channel_id, seq, doc_id, doc_kind, author_id, recipient_id, key_id, client_nonce,"
     " sent_at_ms, member_epoch, ciphertext) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11);"},
    {SDB_STMT_DOC_OPS_AFTER,
     "SELECT seq, doc_id, doc_kind, author_id, recipient_id, key_id, client_nonce, sent_at_ms, member_epoch,"
     " ciphertext FROM doc_ops WHERE channel_id = ?1 AND seq > ?2 ORDER BY seq LIMIT ?3;"},
    {SDB_STMT_LOAD_CHANNEL_DOCS,
     "SELECT d.channel_id, COUNT(*), COALESCE((SELECT MAX(o.seq) FROM doc_ops o"
     " WHERE o.channel_id = d.channel_id), 0) FROM docs d GROUP BY d.channel_id;"},
    {SDB_STMT_GET_USER_SIDEBAR,
     "SELECT version, updated_at_ms, blob FROM user_sidebar WHERE user_id = ?1;"},
    {SDB_STMT_SET_USER_SIDEBAR,
     "INSERT OR REPLACE INTO user_sidebar (user_id, version, updated_at_ms, blob) VALUES (?1, ?2, ?3, ?4);"},
};

const SdbStmtTable SDB_TABLE_DOCS = {SDB_DOCS_SQL, sizeof(SDB_DOCS_SQL) / sizeof(SDB_DOCS_SQL[0])};

static ErrCode sdb_insert_doc_row(ServerDb *db, const SdbDocOp *op) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_DOC);
    int rc = sdb_bind_id(stmt, 1, op->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, op->doc_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 3, (int)op->doc_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 4, op->author_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, op->sent_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static ErrCode sdb_bump_doc_ops(ServerDb *db, const SdbDocOp *op) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_BUMP_DOC_OPS);
    int rc = sdb_bind_id(stmt, 1, op->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, op->doc_id);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static int sdb_bind_doc_op_ids(sqlite3_stmt *stmt, const SdbDocOp *op) {
    int rc = sdb_bind_id(stmt, 1, op->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, op->seq);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 3, op->doc_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 4, (int)op->doc_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 5, op->author_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 6, op->recipient_id);
    }
    return rc;
}

static ErrCode sdb_insert_doc_op_row(ServerDb *db, const SdbDocOp *op) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_DOC_OP);
    int rc = sdb_bind_doc_op_ids(stmt, op);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 7, (sqlite3_int64)op->key_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 8, (sqlite3_int64)op->client_nonce);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 9, op->sent_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 10, (sqlite3_int64)op->member_epoch);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 11, op->ciphertext.ptr, (int)op->ciphertext.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static bool sdb_doc_op_fits(const SdbDocOp *op) {
    return op->channel_id != 0 && sdb_id_fits(op->channel_id) && op->seq != 0 && sdb_id_fits(op->seq) &&
           sdb_id_fits(op->doc_id) && op->author_id != 0 && sdb_id_fits(op->author_id) &&
           sdb_id_fits(op->recipient_id) && op->sent_at_ms >= 0 && op->ciphertext.ptr != NULL &&
           op->ciphertext.len >= 1 && op->ciphertext.len <= SDB_MAX_DOC_OP_BYTES;
}

static bool sdb_read_doc_op(sqlite3_stmt *stmt, uint64_t channel_id, SdbDocOp *out) {
    SdbDocOp op = {0};
    op.channel_id = channel_id;
    op.seq = sdb_column_id(stmt, 0);
    op.doc_id = sdb_column_id(stmt, 1);
    op.doc_kind = (uint8_t)(sqlite3_column_int(stmt, 2) & 0xFF);
    op.author_id = sdb_column_id(stmt, 3);
    op.recipient_id = sdb_column_id(stmt, 4);
    sqlite3_int64 key_id = sqlite3_column_int64(stmt, 5);
    op.client_nonce = (uint64_t)sqlite3_column_int64(stmt, 6);
    op.sent_at_ms = sqlite3_column_int64(stmt, 7);
    sqlite3_int64 epoch = sqlite3_column_int64(stmt, 8);
    const void *blob = sqlite3_column_blob(stmt, 9);
    int blen = sqlite3_column_bytes(stmt, 9);
    if (key_id <= 0 || key_id > (sqlite3_int64)UINT32_MAX || epoch < 0 || epoch > (sqlite3_int64)UINT32_MAX ||
        blob == NULL || blen <= 0 || (size_t)blen > SDB_MAX_DOC_OP_BYTES || op.seq == 0 || op.sent_at_ms < 0) {
        return false;
    }
    op.key_id = (uint32_t)key_id;
    op.member_epoch = (uint32_t)epoch;
    op.ciphertext = bytes_make(blob, (size_t)blen);
    *out = op;
    return true;
}

ErrCode sdb_doc_info(ServerDb *db, uint64_t channel_id, uint64_t doc_id, bool *out_found, uint8_t *out_kind,
                     uint32_t *out_op_count) {
    if (db == NULL || out_found == NULL || out_kind == NULL || out_op_count == NULL || !sdb_id_fits(channel_id) ||
        !sdb_id_fits(doc_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DOC_INFO);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, doc_id);
    }
    if (rc != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        sqlite3_int64 count = sqlite3_column_int64(stmt, 1);
        *out_kind = (uint8_t)(sqlite3_column_int(stmt, 0) & 0xFF);
        *out_op_count = (count > 0 && count <= (sqlite3_int64)UINT32_MAX) ? (uint32_t)count : 0u;
        *out_found = true;
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_append_doc_op(ServerDb *db, const SdbDocOp *op, bool is_new_doc) {
    if (db == NULL || op == NULL || !sdb_doc_op_fits(op)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    if (is_new_doc) {
        err = sdb_insert_doc_row(db, op);
    }
    if (err == ERR_OK) {
        err = sdb_bump_doc_ops(db, op);
    }
    if (err == ERR_OK) {
        err = sdb_insert_doc_op_row(db, op);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
    }
    return err;
}

ErrCode sdb_visit_doc_ops_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                SdbDocOpVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(after_seq)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DOC_OPS_AFTER);
    int rc = sdb_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, after_seq);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    if (rc != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbDocOp op = {0};
        if (sdb_read_doc_op(stmt, channel_id, &op) && !visit(&op, userdata)) {
            rc = SQLITE_DONE;
            break;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_load_channel_docs(ServerDb *db, SdbChannelDocsVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_CHANNEL_DOCS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        sqlite3_int64 count = sqlite3_column_int64(stmt, 1);
        uint32_t doc_count = (count > 0 && count <= (sqlite3_int64)UINT32_MAX) ? (uint32_t)count : 0u;
        visit(sdb_column_id(stmt, 0), doc_count, sdb_column_id(stmt, 2), userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_get_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t *out_version, int64_t *out_updated_at_ms,
                             uint8_t *out_blob, size_t blob_cap, size_t *out_len, bool *out_found) {
    if (db == NULL || out_version == NULL || out_updated_at_ms == NULL || out_blob == NULL || out_len == NULL ||
        out_found == NULL || user_id == 0 || !sdb_id_fits(user_id) || blob_cap < SDB_MAX_SIDEBAR_BLOB_BYTES) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    *out_len = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_GET_USER_SIDEBAR);
    if (sdb_bind_id(stmt, 1, user_id) != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        uint64_t version = sdb_column_id(stmt, 0);
        int64_t updated = sqlite3_column_int64(stmt, 1);
        int blen = sqlite3_column_bytes(stmt, 2);
        const void *blob = sqlite3_column_blob(stmt, 2);
        if (version != 0 && updated >= 0 && blob != NULL && blen >= 1 && (size_t)blen <= SDB_MAX_SIDEBAR_BLOB_BYTES) {
            memcpy(out_blob, blob, (size_t)blen);
            *out_version = version;
            *out_updated_at_ms = updated;
            *out_len = (size_t)blen;
            *out_found = true;
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_set_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t version, int64_t updated_at_ms,
                             ByteSlice blob) {
    if (db == NULL || user_id == 0 || !sdb_id_fits(user_id) || version == 0 || !sdb_id_fits(version) ||
        updated_at_ms < 0 || blob.ptr == NULL || blob.len == 0 || blob.len > SDB_MAX_SIDEBAR_BLOB_BYTES) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_USER_SIDEBAR);
    int rc = sdb_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 2, version);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, updated_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 4, blob.ptr, (int)blob.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}
