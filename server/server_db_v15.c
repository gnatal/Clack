// Part 16 (protocol v15): channel metadata and lifecycle, group DMs, the
// per-channel E2EE document log, the sealed sidebar layout and guests. Every
// query is a prepared statement with bound parameters (see SDB_SQL in
// server_db.c). Rows read back are validated by the hub like wire input.

#include <stdio.h>
#include <string.h>

#include "server_db_internal.h"

static int sdb_v15_bind_text(sqlite3_stmt *stmt, int index, StrSlice text) {
    if (text.len > (size_t)INT32_MAX) {
        return SQLITE_TOOBIG;
    }
    return sqlite3_bind_text(stmt, index, (text.len > 0) ? text.ptr : "", (int)text.len, SQLITE_TRANSIENT);
}

static int sdb_v15_bind_id(sqlite3_stmt *stmt, int index, uint64_t id) {
    return sqlite3_bind_int64(stmt, index, (sqlite3_int64)id);
}

// One-parameter write keyed by channel id.
static ErrCode sdb_write_channel(ServerDb *db, SdbStmt which, uint64_t channel_id) {
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    return sdb_step_write(db, stmt, sdb_v15_bind_id(stmt, 1, channel_id), NULL);
}

static ErrCode sdb_set_channel_text(ServerDb *db, SdbStmt which, uint64_t channel_id, StrSlice text) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id) || !sdb_text_fits(text)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    int rc = sdb_v15_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_text(stmt, 2, text);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// ===========================================================================
// Loading
// ===========================================================================

void sdb_read_channel_v15(sqlite3_stmt *stmt, SdbChannel *channel) {
    channel->kind = (uint8_t)(sqlite3_column_int(stmt, 5) & 0xFF);
    channel->visibility = (uint8_t)(sqlite3_column_int(stmt, 6) & 0xFF);
    channel->topic = sdb_column_text(stmt, 7);
    channel->description = sdb_column_text(stmt, 8);
    channel->is_archived = sqlite3_column_int(stmt, 9) != 0;
    channel->is_deleted = sqlite3_column_int(stmt, 10) != 0;
    sqlite3_int64 epoch = sqlite3_column_int64(stmt, 11);
    channel->member_epoch = (epoch > 0 && epoch <= (sqlite3_int64)UINT32_MAX) ? (uint32_t)epoch : 0u;
    sqlite3_int64 created = sqlite3_column_int64(stmt, 12);
    channel->created_at_ms = (created > 0) ? (int64_t)created : 0;
}

// ===========================================================================
// Channel lifecycle
// ===========================================================================

static ErrCode sdb_insert_group_dm_row(ServerDb *db, StrSlice key_name, uint64_t creator_id, int64_t now_ms,
                                       uint64_t *out_id) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_GROUP_DM);
    int rc = sdb_v15_bind_text(stmt, 1, key_name);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 2, creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_insert_group_dm(ServerDb *db, StrSlice key_name, uint64_t creator_id, int64_t now_ms,
                            const uint64_t *member_ids, size_t count, uint64_t *out_id) {
    if (db == NULL || out_id == NULL || member_ids == NULL || count == 0 || !sdb_text_fits(key_name) ||
        creator_id == 0 || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t id = 0;
    err = sdb_insert_group_dm_row(db, key_name, creator_id, now_ms, &id);
    for (size_t i = 0; err == ERR_OK && i < count; i++) {
        err = sdb_insert_member(db, id, member_ids[i], now_ms);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
        return err;
    }
    *out_id = id;
    return ERR_OK;
}

ErrCode sdb_set_channel_name(ServerDb *db, uint64_t channel_id, StrSlice name) {
    return sdb_set_channel_text(db, SDB_STMT_SET_CHANNEL_NAME, channel_id, name);
}

ErrCode sdb_set_channel_topic(ServerDb *db, uint64_t channel_id, StrSlice topic) {
    return sdb_set_channel_text(db, SDB_STMT_SET_CHANNEL_TOPIC, channel_id, topic);
}

ErrCode sdb_set_channel_description(ServerDb *db, uint64_t channel_id, StrSlice description) {
    return sdb_set_channel_text(db, SDB_STMT_SET_CHANNEL_DESCRIPTION, channel_id, description);
}

ErrCode sdb_set_channel_visibility(ServerDb *db, uint64_t channel_id, uint8_t visibility) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id) || visibility > 1u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_CHANNEL_VISIBILITY);
    int rc = sdb_v15_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 2, (int)visibility);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_set_channel_archived(ServerDb *db, uint64_t channel_id, int64_t archived_at_ms) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id) || archived_at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_CHANNEL_ARCHIVED);
    int rc = sdb_v15_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = (archived_at_ms == 0) ? sqlite3_bind_null(stmt, 2) : sqlite3_bind_int64(stmt, 2, archived_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_convert_group_dm(ServerDb *db, uint64_t channel_id, StrSlice name, uint64_t creator_id) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id) || !sdb_text_fits(name) ||
        creator_id == 0 || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_CONVERT_GROUP_DM);
    int rc = sdb_v15_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_text(stmt, 2, name);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 3, creator_id);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// A deleted channel's name becomes "#deleted-<id>": unique, and impossible
// to create ('#' is not a channel name character), so the name is free.
static ErrCode sdb_mark_channel_deleted(ServerDb *db, uint64_t channel_id, int64_t now_ms) {
    char name[48];
    int n = snprintf(name, sizeof(name), "#deleted-%llu", (unsigned long long)channel_id);
    if (n <= 0 || (size_t)n >= sizeof(name)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MARK_CHANNEL_DELETED);
    int rc = sdb_v15_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 3, name, n, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_channel(ServerDb *db, uint64_t channel_id, int64_t now_ms) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    static const SdbStmt CLEANUP[] = {
        SDB_STMT_DELETE_CHANNEL_MEMBERS, SDB_STMT_DELETE_CHANNEL_PINS, SDB_STMT_DELETE_CHANNEL_CURSORS,
        SDB_STMT_DELETE_CHANNEL_SENDER_KEYS, SDB_STMT_DELETE_CHANNEL_DOCS, SDB_STMT_DELETE_CHANNEL_DOC_OPS,
    };
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_mark_channel_deleted(db, channel_id, now_ms);
    for (size_t i = 0; err == ERR_OK && i < sizeof(CLEANUP) / sizeof(CLEANUP[0]); i++) {
        err = sdb_write_channel(db, CLEANUP[i], channel_id);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
    }
    return err;
}

ErrCode sdb_bump_member_epoch(ServerDb *db, uint64_t channel_id) {
    if (db == NULL || channel_id == 0 || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    return sdb_write_channel(db, SDB_STMT_BUMP_MEMBER_EPOCH, channel_id);
}

// ===========================================================================
// Documents
// ===========================================================================

ErrCode sdb_doc_info(ServerDb *db, uint64_t channel_id, uint64_t doc_id, bool *out_found, uint8_t *out_kind,
                     uint32_t *out_op_count) {
    if (db == NULL || out_found == NULL || out_kind == NULL || out_op_count == NULL || !sdb_id_fits(channel_id) ||
        !sdb_id_fits(doc_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DOC_INFO);
    int rc = sdb_v15_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 2, doc_id);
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

static ErrCode sdb_insert_doc_row(ServerDb *db, const SdbDocOp *op) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_DOC);
    int rc = sdb_v15_bind_id(stmt, 1, op->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 2, op->doc_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 3, (int)op->doc_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 4, op->author_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, op->sent_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static ErrCode sdb_bump_doc_ops(ServerDb *db, const SdbDocOp *op) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_BUMP_DOC_OPS);
    int rc = sdb_v15_bind_id(stmt, 1, op->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 2, op->doc_id);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static int sdb_bind_doc_op_ids(sqlite3_stmt *stmt, const SdbDocOp *op) {
    int rc = sdb_v15_bind_id(stmt, 1, op->channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 2, op->seq);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 3, op->doc_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 4, (int)op->doc_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 5, op->author_id);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 6, op->recipient_id);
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
        // Stored as its two's complement bits; read back unchanged.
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

// Columns: seq, doc_id, doc_kind, author_id, recipient_id, key_id,
// client_nonce, sent_at_ms, member_epoch, ciphertext.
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

ErrCode sdb_visit_doc_ops_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                SdbDocOpVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(after_seq)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DOC_OPS_AFTER);
    int rc = sdb_v15_bind_id(stmt, 1, channel_id);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 2, after_seq);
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

// ===========================================================================
// Sidebar layout (opaque; same shape as Part 14B bookmarks)
// ===========================================================================

ErrCode sdb_get_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t *out_version, int64_t *out_updated_at_ms,
                             uint8_t *out_blob, size_t blob_cap, size_t *out_len, bool *out_found) {
    if (db == NULL || out_version == NULL || out_updated_at_ms == NULL || out_blob == NULL || out_len == NULL ||
        out_found == NULL || user_id == 0 || !sdb_id_fits(user_id) || blob_cap < SDB_MAX_SIDEBAR_BLOB_BYTES) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    *out_len = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_GET_USER_SIDEBAR);
    if (sdb_v15_bind_id(stmt, 1, user_id) != SQLITE_OK) {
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
    int rc = sdb_v15_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 2, version);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, updated_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 4, blob.ptr, (int)blob.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// ===========================================================================
// Guests
// ===========================================================================

ErrCode sdb_set_user_guest(ServerDb *db, uint64_t user_id, uint8_t guest_kind) {
    if (db == NULL || user_id == 0 || !sdb_id_fits(user_id) || guest_kind > 2u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_USER_GUEST);
    int rc = sdb_v15_bind_id(stmt, 1, user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 2, (int)guest_kind);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_insert_remote_user(ServerDb *db, StrSlice name, uint64_t global_id,
                               const uint8_t token_hash[SDB_TOKEN_HASH_BYTES], int64_t now_ms, uint64_t *out_id) {
    if (db == NULL || token_hash == NULL || out_id == NULL || global_id == 0 || !sdb_id_fits(global_id) ||
        !sdb_text_fits(name) || name.len == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_REMOTE_USER);
    int rc = sdb_v15_bind_text(stmt, 1, name);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, token_hash, (int)SDB_TOKEN_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_v15_bind_id(stmt, 4, global_id);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_set_invite_guest(ServerDb *db, uint64_t invite_id, uint8_t guest_kind, ByteSlice channel_ids) {
    if (db == NULL || invite_id == 0 || !sdb_id_fits(invite_id) || guest_kind > 2u || channel_ids.len % 8u != 0 ||
        channel_ids.len > SDB_MAX_GUEST_CHANNELS * 8u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_INVITE_GUEST);
    int rc = sdb_v15_bind_id(stmt, 1, invite_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 2, (int)guest_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_blob_or_null(stmt, 3, channel_ids);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static uint64_t sdb_read_u64_be(const uint8_t *p) {
    uint64_t value = 0;
    for (size_t i = 0; i < 8u; i++) {
        value = (value << 8) | (uint64_t)p[i];
    }
    return value;
}

static void sdb_read_guest_ids(sqlite3_stmt *stmt, uint64_t *out_ids, size_t cap, size_t *out_count) {
    const uint8_t *blob = sqlite3_column_blob(stmt, 1);
    int blen = sqlite3_column_bytes(stmt, 1);
    if (blob == NULL || blen <= 0 || blen % 8 != 0) {
        return;
    }
    size_t count = (size_t)blen / 8u;
    for (size_t i = 0; i < count && i < cap; i++) {
        out_ids[i] = sdb_read_u64_be(blob + i * 8u);
        *out_count = i + 1u;
    }
}

ErrCode sdb_invite_guest(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint8_t *out_kind,
                         uint64_t *out_ids, size_t cap, size_t *out_count) {
    if (db == NULL || code_hash == NULL || out_kind == NULL || out_ids == NULL || out_count == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_kind = 0;
    *out_count = 0;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INVITE_GUEST);
    if (sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT) != SQLITE_OK) {
        sqlite3_reset(stmt);
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *out_kind = (uint8_t)(sqlite3_column_int(stmt, 0) & 0xFF);
        sdb_read_guest_ids(stmt, out_ids, cap, out_count);
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}
