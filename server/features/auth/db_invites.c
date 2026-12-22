#include "features/auth/db_invites.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_INVITES_SQL[] = {
    {SDB_STMT_INSERT_INVITE,
     "INSERT INTO invites (code_hash, creator_id, created_at_ms, expires_at_ms, max_uses)"
     " VALUES (?1, ?2, ?3, ?4, ?5);"},
    {SDB_STMT_FIND_INVITE,
     "SELECT id, code_hash, creator_id, created_at_ms, expires_at_ms, max_uses, uses_count, revoked"
     " FROM invites WHERE code_hash = ?1;"},
    {SDB_STMT_REDEEM_INVITE,
     "UPDATE invites SET uses_count = uses_count + 1"
     " WHERE code_hash = ?1 AND revoked = 0 AND (expires_at_ms = 0 OR expires_at_ms > ?2)"
     " AND (max_uses = 0 OR uses_count < max_uses);"},
    {SDB_STMT_INSERT_REDEMPTION,
     "INSERT INTO invite_redemptions (invite_id, user_id, redeemed_at_ms) VALUES (?1, ?2, ?3);"},
    {SDB_STMT_REVOKE_INVITE,
     "UPDATE invites SET revoked = 1 WHERE id = ?1 AND (?2 = 0 OR creator_id = ?2);"},
    {SDB_STMT_REVOKE_INVITE_BY_HASH,
     "UPDATE invites SET revoked = 1 WHERE code_hash = ?1;"},
    {SDB_STMT_LIST_INVITES,
     "SELECT id, code_hash, creator_id, created_at_ms, expires_at_ms, max_uses, uses_count, revoked"
     " FROM invites WHERE (?1 = 0 OR creator_id = ?1) AND id > ?2 ORDER BY id LIMIT ?3;"},
    {SDB_STMT_SET_INVITE_GUEST,
     "UPDATE invites SET guest_kind = ?2, guest_channels = ?3 WHERE id = ?1;"},
    {SDB_STMT_INVITE_GUEST,
     "SELECT guest_kind, guest_channels FROM invites WHERE code_hash = ?1;"},
};

const SdbStmtTable SDB_TABLE_INVITES = {SDB_INVITES_SQL, sizeof(SDB_INVITES_SQL) / sizeof(SDB_INVITES_SQL[0])};

static bool sdb_read_invite(sqlite3_stmt *stmt, SdbInvite *out) {
    SdbInvite inv = {0};
    inv.id = sdb_column_id(stmt, 0);
    const void *hash = sqlite3_column_blob(stmt, 1);
    if (inv.id == 0 || hash == NULL || sqlite3_column_bytes(stmt, 1) != (int)SDB_INVITE_HASH_BYTES) {
        return false;
    }
    memcpy(inv.code_hash, hash, SDB_INVITE_HASH_BYTES);
    inv.creator_id = sdb_column_id(stmt, 2);
    inv.created_at_ms = sqlite3_column_int64(stmt, 3);
    inv.expires_at_ms = sqlite3_column_int64(stmt, 4);
    inv.max_uses = sdb_column_u32(stmt, 5);
    inv.uses_count = sdb_column_u32(stmt, 6);
    inv.is_revoked = sqlite3_column_int(stmt, 7) != 0;
    if (inv.created_at_ms < 0 || inv.expires_at_ms < 0) {
        return false;
    }
    *out = inv;
    return true;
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

bool sdb_invite_is_usable(const SdbInvite *invite, int64_t now_ms) {
    if (invite == NULL || invite->is_revoked) {
        return false;
    }
    if (invite->expires_at_ms != 0 && invite->expires_at_ms <= now_ms) {
        return false;
    }
    return invite->max_uses == 0 || invite->uses_count < invite->max_uses;
}

ErrCode sdb_insert_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t creator_id,
                          int64_t now_ms, int64_t expires_at_ms, uint32_t max_uses, uint64_t *out_id) {
    if (db == NULL || code_hash == NULL || !sdb_id_fits(creator_id) || expires_at_ms < 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_INVITE);
    int rc = sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, expires_at_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)max_uses);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_find_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found,
                        SdbInvite *out_invite) {
    if (db == NULL || code_hash == NULL || out_found == NULL || out_invite == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_FIND_INVITE);
    if (sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    ErrCode err = ERR_OK;
    if (rc == SQLITE_ROW) {
        SdbInvite inv = {0};
        if (sdb_read_invite(stmt, &inv) &&
            crypto_bytes_equal(inv.code_hash, code_hash, SDB_INVITE_HASH_BYTES)) {
            *out_invite = inv;
            *out_found = true;
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_redeem_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                          int64_t now_ms, bool *out_redeemed) {
    if (db == NULL || code_hash == NULL || out_redeemed == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_redeemed = false;
    bool found = false;
    SdbInvite inv = {0};
    ErrCode err = sdb_find_invite(db, code_hash, &found, &inv);
    if (err != ERR_OK || !found) {
        return err;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REDEEM_INVITE);
    int rc = sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, now_ms);
    }
    err = sdb_step_write(db, stmt, rc, NULL);
    if (err != ERR_OK || sqlite3_changes(db->handle) != 1) {
        return err;
    }
    *out_redeemed = true;
    if (user_id == 0) {
        return ERR_OK;
    }
    stmt = sdb_stmt(db, SDB_STMT_INSERT_REDEMPTION);
    rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)inv.id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_revoke_invite(ServerDb *db, uint64_t invite_id, uint64_t creator_id, bool *out_found) {
    if (db == NULL || out_found == NULL || invite_id == 0 || !sdb_id_fits(invite_id) || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REVOKE_INVITE);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)invite_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    *out_found = err == ERR_OK && sqlite3_changes(db->handle) == 1;
    return err;
}

ErrCode sdb_revoke_invite_by_hash(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found) {
    if (db == NULL || code_hash == NULL || out_found == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REVOKE_INVITE_BY_HASH);
    int rc = sqlite3_bind_blob(stmt, 1, code_hash, (int)SDB_INVITE_HASH_BYTES, SQLITE_TRANSIENT);
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    *out_found = err == ERR_OK && sqlite3_changes(db->handle) == 1;
    return err;
}

ErrCode sdb_visit_invites(ServerDb *db, uint64_t creator_id, uint64_t after_id, uint32_t limit,
                          SdbInviteVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(creator_id) || !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LIST_INVITES);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)creator_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)after_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    if (rc != SQLITE_OK) {
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbInvite inv = {0};
        if (sdb_read_invite(stmt, &inv) && !visit(&inv, userdata)) {
            break;
        }
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode sdb_set_invite_guest(ServerDb *db, uint64_t invite_id, uint8_t guest_kind, ByteSlice channel_ids) {
    if (db == NULL || invite_id == 0 || !sdb_id_fits(invite_id) || guest_kind > 2u || channel_ids.len % 8u != 0 ||
        channel_ids.len > SDB_MAX_GUEST_CHANNELS * 8u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_INVITE_GUEST);
    int rc = sdb_bind_id(stmt, 1, invite_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 2, (int)guest_kind);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_blob_or_null(stmt, 3, channel_ids);
    }
    return sdb_step_write(db, stmt, rc, NULL);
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
