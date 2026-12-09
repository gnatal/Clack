// Part 10: membership removal and the Sender Key distribution mailbox.
//
// The hub stores Sender Keys as opaque ciphertext sealed pairwise between
// sender and recipient (X25519 + XChaCha20-Poly1305 + Ed25519, see
// documentation/sender_keys.md). It can route and delete them, never open them.

#include <string.h>

#include "core/log.h"
#include "server_db_internal.h"

static ErrCode sdb_delete_member_rows(ServerDb *db, uint64_t channel_id, uint64_t user_id) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_MEMBER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_DELETE_MEMBER_SENDER_KEYS);
    rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_remove_member(ServerDb *db, uint64_t channel_id, uint64_t user_id) {
    if (db == NULL || channel_id == 0 || user_id == 0 || !sdb_id_fits(channel_id) || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_exec(db, "BEGIN;");
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_delete_member_rows(db, channel_id, user_id);
    if (err != ERR_OK) {
        sdb_exec(db, "ROLLBACK;");
        return err;
    }
    return sdb_exec(db, "COMMIT;");
}

static int sdb_bind_sender_key_route(sqlite3_stmt *stmt, uint64_t channel_id, uint64_t sender_id,
                                     uint64_t recipient_id) {
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)sender_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)recipient_id);
    }
    return rc;
}

ErrCode sdb_put_sender_key(ServerDb *db, uint64_t channel_id, uint64_t sender_id, uint64_t recipient_id,
                           uint32_t epoch, ByteSlice ciphertext, int64_t now_ms, uint32_t keep_epochs) {
    bool ids_ok = sdb_id_fits(channel_id) && sdb_id_fits(sender_id) && sdb_id_fits(recipient_id);
    if (db == NULL || !ids_ok || channel_id == 0 || sender_id == 0 || recipient_id == 0 || epoch == 0 ||
        ciphertext.ptr == NULL || ciphertext.len == 0 || ciphertext.len > SDB_MAX_SENDER_KEY_BYTES ||
        keep_epochs == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_PUT_SENDER_KEY);
    int rc = sdb_bind_sender_key_route(stmt, channel_id, sender_id, recipient_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)epoch);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 5, ciphertext.ptr, (int)ciphertext.len, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 6, now_ms);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_PRUNE_SENDER_KEYS);
    rc = sdb_bind_sender_key_route(stmt, channel_id, sender_id, recipient_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)keep_epochs);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// Copies one SELECT row; false when a column is out of range (corrupt file).
static bool sdb_read_sender_key(sqlite3_stmt *stmt, SdbSenderKey *out) {
    memset(out, 0, sizeof(*out));
    out->row_id = sdb_column_id(stmt, 0);
    out->channel_id = sdb_column_id(stmt, 1);
    out->sender_id = sdb_column_id(stmt, 2);
    sqlite3_int64 epoch = sqlite3_column_int64(stmt, 3);
    const void *blob = sqlite3_column_blob(stmt, 4);
    int len = sqlite3_column_bytes(stmt, 4);
    if (out->row_id == 0 || out->channel_id == 0 || out->sender_id == 0 || epoch <= 0 ||
        epoch > (sqlite3_int64)UINT32_MAX || blob == NULL || len <= 0 ||
        (size_t)len > SDB_MAX_SENDER_KEY_BYTES) {
        return false;
    }
    out->epoch = (uint32_t)epoch;
    memcpy(out->ciphertext, blob, (size_t)len);
    out->ciphertext_len = (size_t)len;
    return true;
}

ErrCode sdb_next_sender_key(ServerDb *db, uint64_t recipient_id, uint64_t after_row_id, bool *out_found,
                            SdbSenderKey *out_key) {
    if (db == NULL || out_found == NULL || out_key == NULL || !sdb_id_fits(recipient_id) ||
        !sdb_id_fits(after_row_id)) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    uint64_t cursor = after_row_id;
    // Skips (rather than stops at) a malformed row, so one corrupt row
    // cannot hide every later key.
    for (;;) {
        sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_NEXT_SENDER_KEY);
        int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)recipient_id);
        if (rc == SQLITE_OK) {
            rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)cursor);
        }
        rc = (rc == SQLITE_OK) ? sqlite3_step(stmt) : rc;
        if (rc == SQLITE_DONE) {
            sqlite3_reset(stmt);
            return ERR_OK;
        }
        if (rc != SQLITE_ROW) {
            sqlite3_reset(stmt);
            return ERR_DB;
        }
        bool is_valid = sdb_read_sender_key(stmt, out_key);
        uint64_t row_id = sdb_column_id(stmt, 0);
        sqlite3_reset(stmt);
        if (is_valid) {
            *out_found = true;
            return ERR_OK;
        }
        LOG_WARN("skipping malformed sender key row %llu", (unsigned long long)row_id);
        if (row_id <= cursor) {
            return ERR_DB;
        }
        cursor = row_id;
    }
}
