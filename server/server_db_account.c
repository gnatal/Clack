// Accounts, sessions, profiles and hub keys (Part 5). Every query is a
// prepared statement from server_db.c's table, with bound parameters.

#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "server_db_internal.h"

// ===========================================================================
// Users: profile columns of LOAD_USERS
// ===========================================================================

// Columns: 8 small sha, 9 small size, 10 large sha, 11 large size. Anything
// malformed (a tampered database) reads as "no avatar".
static void sdb_read_avatar(sqlite3_stmt *stmt, AvatarPair *out) {
    *out = (AvatarPair){0};
    const void *small_sha = sqlite3_column_blob(stmt, 8);
    const void *large_sha = sqlite3_column_blob(stmt, 10);
    if (small_sha == NULL || large_sha == NULL || sqlite3_column_bytes(stmt, 8) != (int)ATTACH_SHA256_BYTES ||
        sqlite3_column_bytes(stmt, 10) != (int)ATTACH_SHA256_BYTES) {
        return;
    }
    sqlite3_int64 small_size = sqlite3_column_int64(stmt, 9);
    sqlite3_int64 large_size = sqlite3_column_int64(stmt, 11);
    if (small_size <= 0 || large_size <= 0) {
        return;
    }
    AvatarPair pair = {.has_avatar = true};
    memcpy(pair.small.sha256, small_sha, ATTACH_SHA256_BYTES);
    pair.small.size = (uint64_t)small_size;
    memcpy(pair.large.sha256, large_sha, ATTACH_SHA256_BYTES);
    pair.large.size = (uint64_t)large_size;
    if (avatar_pair_is_valid(&pair)) {
        *out = pair;
    }
}

void sdb_read_user_profile(sqlite3_stmt *stmt, SdbUser *user) {
    user->has_password = sqlite3_column_int(stmt, 3) != 0;
    user->display_name = sdb_column_text(stmt, 4);
    user->status = sdb_column_text(stmt, 5);
    user->bio = sdb_column_text(stmt, 6);
    user->profile_rev = sdb_column_id(stmt, 7);
    sdb_read_avatar(stmt, &user->avatar);
    // Part 9: columns 12..14 carry the signed E2EE public bundle (if published).
    user->has_e2ee_key = false;
    const void *ed = sqlite3_column_blob(stmt, 12);
    const void *x = sqlite3_column_blob(stmt, 13);
    const void *sig = sqlite3_column_blob(stmt, 14);
    if (ed != NULL && x != NULL && sig != NULL &&
        sqlite3_column_bytes(stmt, 12) == (int)E2EE_ED25519_PK_BYTES &&
        sqlite3_column_bytes(stmt, 13) == (int)E2EE_X25519_PK_BYTES &&
        sqlite3_column_bytes(stmt, 14) == (int)E2EE_SIG_BYTES) {
        memcpy(user->e2ee_key.ed25519_pk, ed, E2EE_ED25519_PK_BYTES);
        memcpy(user->e2ee_key.x25519_pk, x, E2EE_X25519_PK_BYTES);
        memcpy(user->e2ee_key.signature, sig, E2EE_SIG_BYTES);
        if (e2ee_bundle_verify(&user->e2ee_key)) {
            user->has_e2ee_key = true;
        } else {
            memset(&user->e2ee_key, 0, sizeof(user->e2ee_key));
        }
    }
    // Part 15: the extras blob is checked by the hub like wire input.
    const void *extras = sqlite3_column_blob(stmt, 15);
    int extras_len = sqlite3_column_bytes(stmt, 15);
    user->profile_extras = (extras != NULL && extras_len > 0) ? bytes_make(extras, (size_t)extras_len)
                                                              : bytes_make(NULL, 0);
    user->is_deactivated = sqlite3_column_type(stmt, 16) != SQLITE_NULL;
    user->guest_kind = (uint8_t)(sqlite3_column_int(stmt, 17) & 0xFF);  // Part 16; validated by the hub.
    sqlite3_int64 remote = sqlite3_column_int64(stmt, 18);
    user->remote_global_id = (remote > 0) ? (uint64_t)remote : 0u;
}

ErrCode sdb_set_user_e2ee_key(ServerDb *db, uint64_t user_id, const E2eePublicBundle *bundle) {
    if (db == NULL || bundle == NULL || !sdb_id_fits(user_id) || !e2ee_bundle_verify(bundle)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_USER_E2EE_KEY);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, bundle->ed25519_pk, E2EE_ED25519_PK_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 3, bundle->x25519_pk, E2EE_X25519_PK_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 4, bundle->signature, E2EE_SIG_BYTES, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// ===========================================================================
// hub_meta
// ===========================================================================

ErrCode sdb_meta_get(ServerDb *db, const char *key, uint8_t *out, size_t len, bool *out_found) {
    if (db == NULL || key == NULL || out == NULL || out_found == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_META_GET);
    if (sqlite3_bind_text(stmt, 1, key, -1, SQLITE_TRANSIENT) != SQLITE_OK) {
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const void *value = sqlite3_column_blob(stmt, 0);
        if (value == NULL || sqlite3_column_bytes(stmt, 0) != (int)len) {
            err = ERR_BUFFER_TOO_SMALL;
        } else {
            memcpy(out, value, len);
            *out_found = true;
        }
    } else if (rc != SQLITE_DONE) {
        err = ERR_DB;
    }
    sqlite3_reset(stmt);  // Also drops SQLite's copy of the value.
    return err;
}

ErrCode sdb_meta_set(ServerDb *db, const char *key, ByteSlice value) {
    if (db == NULL || key == NULL || value.ptr == NULL || value.len == 0 || value.len > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_META_SET);
    int rc = sqlite3_bind_text(stmt, 1, key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, value.ptr, (int)value.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// ===========================================================================
// Passwords and profiles
// ===========================================================================

ErrCode sdb_password_hash(ServerDb *db, uint64_t user_id, char out_hash[SDB_PASSWORD_HASH_CHARS], bool *out_has) {
    if (db == NULL || out_hash == NULL || out_has == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_has = false;
    out_hash[0] = '\0';
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_PASSWORD_HASH);
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW && sqlite3_column_type(stmt, 0) == SQLITE_TEXT) {
        StrSlice hash = sdb_column_text(stmt, 0);
        // A stored hash that does not fit is treated as no match, never cut.
        if (hash.len > 0 && hash.len < SDB_PASSWORD_HASH_CHARS) {
            memcpy(out_hash, hash.ptr, hash.len);
            out_hash[hash.len] = '\0';
            *out_has = true;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_set_password_hash(ServerDb *db, uint64_t user_id, const char *password_hash) {
    if (db == NULL || password_hash == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_PASSWORD);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 2, password_hash, -1, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static int sdb_bind_slice(sqlite3_stmt *stmt, int index, StrSlice text) {
    return sqlite3_bind_text(stmt, index, (text.len > 0) ? text.ptr : "", (int)text.len, SQLITE_TRANSIENT);
}

ErrCode sdb_set_profile(ServerDb *db, uint64_t user_id, StrSlice display_name, StrSlice status, StrSlice bio,
                        uint64_t revision) {
    if (db == NULL || !sdb_id_fits(user_id) || !sdb_id_fits(revision) || !sdb_text_fits(display_name) ||
        !sdb_text_fits(status) || !sdb_text_fits(bio)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_PROFILE);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_slice(stmt, 2, display_name);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_slice(stmt, 3, status);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_slice(stmt, 4, bio);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)revision);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// Binds one rendition (sha, size) at `index`, `index + 1`, or two NULLs.
static int sdb_bind_avatar_ref(sqlite3_stmt *stmt, int index, const AvatarRef *ref) {
    if (ref == NULL) {
        int rc = sqlite3_bind_null(stmt, index);
        return (rc == SQLITE_OK) ? sqlite3_bind_null(stmt, index + 1) : rc;
    }
    int rc = sqlite3_bind_blob(stmt, index, ref->sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    return (rc == SQLITE_OK) ? sqlite3_bind_int64(stmt, index + 1, (sqlite3_int64)ref->size) : rc;
}

ErrCode sdb_set_avatar(ServerDb *db, uint64_t user_id, const AvatarPair *avatar, uint64_t revision) {
    if (db == NULL || avatar == NULL || !avatar_pair_is_valid(avatar) || !sdb_id_fits(user_id) ||
        !sdb_id_fits(revision)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_AVATAR);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_avatar_ref(stmt, 2, avatar->has_avatar ? &avatar->small : NULL);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_avatar_ref(stmt, 4, avatar->has_avatar ? &avatar->large : NULL);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 6, (sqlite3_int64)revision);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// ===========================================================================
// Sessions
// ===========================================================================

ErrCode sdb_insert_session(ServerDb *db, uint64_t user_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms, uint64_t *out_session_id) {
    if (db == NULL || secret_hash == NULL || out_session_id == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_SESSION);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, secret_hash, (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, expires_at_ms);
    }
    return sdb_step_write(db, stmt, rc, out_session_id);
}

ErrCode sdb_find_session(ServerDb *db, uint64_t session_id, bool *out_found, SdbSession *out_session) {
    if (db == NULL || out_found == NULL || out_session == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    if (!sdb_id_fits(session_id)) {
        return ERR_OK;  // A forged id beyond SQLite's range: simply unknown.
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_FIND_SESSION);
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)session_id) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const void *hash = sqlite3_column_blob(stmt, 1);
        if (hash != NULL && sqlite3_column_bytes(stmt, 1) == (int)SDB_SECRET_HASH_BYTES) {
            out_session->user_id = sdb_column_id(stmt, 0);
            memcpy(out_session->secret_hash, hash, SDB_SECRET_HASH_BYTES);
            out_session->expires_at_ms = sqlite3_column_int64(stmt, 2);
            *out_found = true;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_delete_session(ServerDb *db, uint64_t session_id) {
    if (db == NULL || !sdb_id_fits(session_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_SESSION);
    return sdb_step_write(db, stmt, sqlite3_bind_int64(stmt, 1, (sqlite3_int64)session_id), NULL);
}

ErrCode sdb_prune_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t keep) {
    if (db == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_PRUNE_EXPIRED);
    ErrCode err = sdb_step_write(db, stmt, sqlite3_bind_int64(stmt, 1, now_ms), NULL);
    if (err != ERR_OK || user_id == 0) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_PRUNE_USER_SESSIONS);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)keep);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_refresh_session(ServerDb *db, uint64_t session_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                            int64_t expires_at_ms) {
    if (db == NULL || secret_hash == NULL || !sdb_id_fits(session_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REFRESH_SESSION);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)session_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, secret_hash, (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, expires_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_user_sessions(ServerDb *db, uint64_t user_id) {
    if (db == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_USER_SESSIONS);
    return sdb_step_write(db, stmt, sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id), NULL);
}

ErrCode sdb_find_user_id(ServerDb *db, StrSlice name, bool *out_found, uint64_t *out_user_id) {
    if (db == NULL || out_found == NULL || out_user_id == NULL || name.ptr == NULL || name.len > INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_USER_ID_BY_NAME);
    if (sqlite3_bind_text(stmt, 1, name.ptr, (int)name.len, SQLITE_TRANSIENT) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *out_user_id = sdb_column_id(stmt, 0);
        *out_found = *out_user_id != 0;
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_set_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms) {
    if (db == NULL || code_hash == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_RESET);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, code_hash, (int)SDB_SECRET_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, expires_at_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

// The stored hash and expiry; *out_found false when the user has no code.
static ErrCode sdb_find_reset_code(ServerDb *db, uint64_t user_id, uint8_t out_hash[SDB_SECRET_HASH_BYTES],
                                   int64_t *out_expires_ms, bool *out_found) {
    *out_found = false;
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_FIND_RESET);
    if (sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const void *hash = sqlite3_column_blob(stmt, 0);
        if (hash != NULL && sqlite3_column_bytes(stmt, 0) == (int)SDB_SECRET_HASH_BYTES) {
            memcpy(out_hash, hash, SDB_SECRET_HASH_BYTES);
            *out_expires_ms = sqlite3_column_int64(stmt, 1);
            *out_found = true;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_take_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                            int64_t now_ms, bool *out_matches) {
    if (db == NULL || code_hash == NULL || out_matches == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    *out_matches = false;
    uint8_t stored[SDB_SECRET_HASH_BYTES];
    int64_t expires_ms = 0;
    bool found = false;
    ErrCode err = sdb_find_reset_code(db, user_id, stored, &expires_ms, &found);
    if (err != ERR_OK || !found) {
        return err;
    }
    bool is_expired = expires_ms <= now_ms;
    bool matches = !is_expired && crypto_bytes_equal(stored, code_hash, SDB_SECRET_HASH_BYTES);
    if (matches || is_expired) {
        // Single use: spent before the new password is even hashed.
        sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_RESET);
        err = sdb_step_write(db, stmt, sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id), NULL);
    }
    *out_matches = matches && err == ERR_OK;
    return err;
}

// ===========================================================================
// Blob cleanup (replaced avatars, consumed avatar sources)
// ===========================================================================

ErrCode sdb_blob_is_referenced(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], bool *out_referenced) {
    if (db == NULL || sha256 == NULL || out_referenced == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_BLOB_REFERENCED);
    if (sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    *out_referenced = (rc == SQLITE_ROW);
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_delete_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (db == NULL || sha256 == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_BLOB_OWNERS);
    ErrCode err = sdb_step_write(
        db, stmt, sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT), NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_DELETE_BLOB);
    return sdb_step_write(db, stmt, sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT),
                          NULL);
}
