#include "features/account/db_users.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_USERS_SQL[] = {
    {SDB_STMT_LOAD_USERS,
     "SELECT id, name, token_hash, password_hash IS NOT NULL, display_name, status, bio, profile_rev,"
     " avatar_small_sha, avatar_small_size, avatar_large_sha, avatar_large_size,"
     " e2ee_ed25519_pk, e2ee_x25519_pk, e2ee_bundle_sig, profile_extras, deactivated_at_ms, guest_kind,"
     " remote_global_id FROM users ORDER BY id;"},
    {SDB_STMT_INSERT_USER,
     "INSERT INTO users (name, token_hash, created_at_ms, password_hash) VALUES (?1, ?2, ?3, ?4);"},
    {SDB_STMT_SET_USER_E2EE_KEY,
     "UPDATE users SET e2ee_ed25519_pk = ?2, e2ee_x25519_pk = ?3, e2ee_bundle_sig = ?4 "
     "WHERE id = ?1;"},
    {SDB_STMT_SET_PROFILE,
     "UPDATE users SET display_name = ?2, status = ?3, bio = ?4, profile_rev = ?5 WHERE id = ?1;"},
    {SDB_STMT_SET_AVATAR,
     "UPDATE users SET avatar_small_sha = ?2, avatar_small_size = ?3, avatar_large_sha = ?4,"
     " avatar_large_size = ?5, profile_rev = ?6 WHERE id = ?1;"},
    {SDB_STMT_USER_ID_BY_NAME,
     "SELECT id FROM users WHERE name = ?1;"},
    {SDB_STMT_SET_PROFILE_EXTRAS,
     "UPDATE users SET profile_extras = ?2, profile_rev = ?3 WHERE id = ?1;"},
    {SDB_STMT_DEACTIVATE_USER,
     "UPDATE users SET password_hash = NULL, token_hash = ?2, display_name = '', status = '', bio = '',"
     " profile_extras = NULL, avatar_small_sha = NULL, avatar_small_size = NULL, avatar_large_sha = NULL,"
     " avatar_large_size = NULL, e2ee_ed25519_pk = NULL, e2ee_x25519_pk = NULL, e2ee_bundle_sig = NULL,"
     " profile_rev = ?3, deactivated_at_ms = ?4 WHERE id = ?1;"},
    {SDB_STMT_DELETE_USER_MEMBERSHIPS,
     "DELETE FROM channel_members WHERE user_id = ?1;"},
    {SDB_STMT_DELETE_USER_CURSORS,
     "DELETE FROM read_cursors WHERE user_id = ?1;"},
    {SDB_STMT_DELETE_USER_SCHEDULED,
     "DELETE FROM scheduled_messages WHERE user_id = ?1;"},
    {SDB_STMT_DELETE_USER_BOOKMARKS,
     "DELETE FROM user_bookmarks WHERE user_id = ?1;"},
    {SDB_STMT_DELETE_USER_SENDER_KEYS,
     "DELETE FROM sender_key_dist WHERE sender_id = ?1 OR recipient_id = ?1;"},
    {SDB_STMT_DELETE_TOTP,
     "DELETE FROM user_totp WHERE user_id = ?1;"},
    {SDB_STMT_DELETE_RECOVERY_CODES,
     "DELETE FROM totp_recovery_codes WHERE user_id = ?1;"},
    {SDB_STMT_DELETE_KEY_BACKUP,
     "DELETE FROM key_backups WHERE user_id = ?1;"},
    {SDB_STMT_DELETE_USER_SIDEBAR,
     "DELETE FROM user_sidebar WHERE user_id = ?1;"},
    {SDB_STMT_LOAD_USER_GROUPS,
     "SELECT id, name, creator_id, members FROM user_groups ORDER BY id;"},
    {SDB_STMT_INSERT_USER_GROUP,
     "INSERT INTO user_groups (name, creator_id, created_at_ms, members) VALUES (?1, ?2, ?3, ?4);"},
    {SDB_STMT_UPDATE_USER_GROUP,
     "UPDATE user_groups SET name = ?2, members = ?3 WHERE id = ?1;"},
    {SDB_STMT_DELETE_USER_GROUP,
     "DELETE FROM user_groups WHERE id = ?1;"},
    {SDB_STMT_SET_USER_GUEST,
     "UPDATE users SET guest_kind = ?2 WHERE id = ?1;"},
    {SDB_STMT_INSERT_REMOTE_USER,
     "INSERT INTO users (name, token_hash, created_at_ms, password_hash, remote_global_id)"
     " VALUES (?1, ?2, ?3, NULL, ?4);"},
};

const SdbStmtTable SDB_TABLE_USERS = {SDB_USERS_SQL, sizeof(SDB_USERS_SQL) / sizeof(SDB_USERS_SQL[0])};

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

static int sdb_bind_avatar_ref(sqlite3_stmt *stmt, int index, const AvatarRef *ref) {
    if (ref == NULL) {
        int rc = sqlite3_bind_null(stmt, index);
        return (rc == SQLITE_OK) ? sqlite3_bind_null(stmt, index + 1) : rc;
    }
    int rc = sqlite3_bind_blob(stmt, index, ref->sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    return (rc == SQLITE_OK) ? sqlite3_bind_int64(stmt, index + 1, (sqlite3_int64)ref->size) : rc;
}

static ErrCode sdb_deactivate_row(ServerDb *db, uint64_t user_id, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES],
                                  uint64_t revision, int64_t now_ms) {
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DEACTIVATE_USER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, token_hash, (int)SDB_TOKEN_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)revision);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)now_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_load_users(ServerDb *db, SdbUserVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_USERS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const void *hash = sqlite3_column_blob(stmt, 2);
        if (hash == NULL || sqlite3_column_bytes(stmt, 2) != (int)SDB_TOKEN_HASH_BYTES) {
            LOG_WARN("skipping user row with a malformed token hash");
            continue;
        }
        SdbUser user = {.id = sdb_column_id(stmt, 0), .name = sdb_column_text(stmt, 1),
                        .token_hash = hash};
        sdb_read_user_profile(stmt, &user);
        visit(&user, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_insert_user(ServerDb *db, StrSlice name, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES],
                        const char *password_hash, int64_t now_ms, uint64_t *out_id) {
    if (db == NULL || token_hash == NULL || out_id == NULL || !sdb_text_fits(name)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_USER);
    int rc = sqlite3_bind_text(stmt, 1, name.ptr, (int)name.len, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, token_hash, (int)SDB_TOKEN_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = (password_hash == NULL) ? sqlite3_bind_null(stmt, 4)
                                     : sqlite3_bind_text(stmt, 4, password_hash, -1, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

void sdb_read_user_profile(sqlite3_stmt *stmt, SdbUser *user) {
    user->has_password = sqlite3_column_int(stmt, 3) != 0;
    user->display_name = sdb_column_text(stmt, 4);
    user->status = sdb_column_text(stmt, 5);
    user->bio = sdb_column_text(stmt, 6);
    user->profile_rev = sdb_column_id(stmt, 7);
    sdb_read_avatar(stmt, &user->avatar);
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
    const void *extras = sqlite3_column_blob(stmt, 15);
    int extras_len = sqlite3_column_bytes(stmt, 15);
    user->profile_extras = (extras != NULL && extras_len > 0) ? bytes_make(extras, (size_t)extras_len)
                                                              : bytes_make(NULL, 0);
    user->is_deactivated = sqlite3_column_type(stmt, 16) != SQLITE_NULL;
    user->guest_kind = (uint8_t)(sqlite3_column_int(stmt, 17) & 0xFF);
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

ErrCode sdb_set_profile(ServerDb *db, uint64_t user_id, StrSlice display_name, StrSlice status, StrSlice bio,
                        uint64_t revision) {
    if (db == NULL || !sdb_id_fits(user_id) || !sdb_id_fits(revision) || !sdb_text_fits(display_name) ||
        !sdb_text_fits(status) || !sdb_text_fits(bio)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_PROFILE);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 2, display_name);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 3, status);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 4, bio);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)revision);
    }
    return sdb_step_write(db, stmt, rc, NULL);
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

ErrCode sdb_write_user(ServerDb *db, SdbStmt which, uint64_t user_id) {
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_set_profile_extras(ServerDb *db, uint64_t user_id, ByteSlice extras, uint64_t revision) {
    if (db == NULL || !sdb_id_fits(user_id) || !sdb_id_fits(revision) || extras.len > 4096u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_PROFILE_EXTRAS);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)user_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_blob_or_null(stmt, 2, extras);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)revision);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_deactivate_user(ServerDb *db, uint64_t user_id, const uint8_t new_token_hash[SDB_TOKEN_HASH_BYTES],
                            uint64_t revision, int64_t now_ms) {
    if (db == NULL || new_token_hash == NULL || !sdb_id_fits(user_id) || !sdb_id_fits(revision)) {
        return ERR_INVALID_ARG;
    }
    static const SdbStmt CLEANUP[] = {
        SDB_STMT_DELETE_USER_SESSIONS,   SDB_STMT_DELETE_USER_MEMBERSHIPS, SDB_STMT_DELETE_USER_CURSORS,
        SDB_STMT_DELETE_USER_SCHEDULED,  SDB_STMT_DELETE_USER_BOOKMARKS,   SDB_STMT_DELETE_USER_SENDER_KEYS,
        SDB_STMT_DELETE_TOTP,            SDB_STMT_DELETE_RECOVERY_CODES,   SDB_STMT_DELETE_KEY_BACKUP,
        SDB_STMT_DELETE_RESET,           SDB_STMT_DELETE_USER_SIDEBAR,     SDB_STMT_DELETE_USER_WARNINGS,
    };
    ErrCode err = sdb_begin(db);
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_deactivate_row(db, user_id, new_token_hash, revision, now_ms);
    for (size_t i = 0; i < sizeof(CLEANUP) / sizeof(CLEANUP[0]) && err == ERR_OK; i++) {
        err = sdb_write_user(db, CLEANUP[i], user_id);
    }
    if (err == ERR_OK) {
        err = sdb_commit(db);
    }
    if (err != ERR_OK) {
        sdb_rollback(db);
    }
    return err;
}

ErrCode sdb_load_user_groups(ServerDb *db, SdbUserGroupVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_USER_GROUPS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbUserGroup group = {0};
        group.id = sdb_column_id(stmt, 0);
        group.name = sdb_column_text(stmt, 1);
        group.creator_id = sdb_column_id(stmt, 2);
        const void *members = sqlite3_column_blob(stmt, 3);
        int members_len = sqlite3_column_bytes(stmt, 3);
        if (members != NULL && members_len > 0) {
            group.member_ids = bytes_make(members, (size_t)members_len);
        }
        visit(&group, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_insert_user_group(ServerDb *db, StrSlice name, uint64_t creator_id, int64_t now_ms,
                              ByteSlice member_ids, uint64_t *out_id) {
    if (db == NULL || out_id == NULL || name.len == 0 || !sdb_text_fits(name) || !sdb_id_fits(creator_id) ||
        member_ids.len > SDB_MAX_GROUP_MEMBER_IDS * 8u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_USER_GROUP);
    int rc = sdb_bind_text(stmt, 1, name);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 4, (member_ids.len > 0) ? member_ids.ptr : (const void *)"",
                               (int)member_ids.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_update_user_group(ServerDb *db, uint64_t group_id, StrSlice name, ByteSlice member_ids) {
    if (db == NULL || !sdb_id_fits(group_id) || name.len == 0 || !sdb_text_fits(name) ||
        member_ids.len > SDB_MAX_GROUP_MEMBER_IDS * 8u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_UPDATE_USER_GROUP);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)group_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 2, name);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 3, (member_ids.len > 0) ? member_ids.ptr : (const void *)"",
                               (int)member_ids.len, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_delete_user_group(ServerDb *db, uint64_t group_id) {
    if (db == NULL || !sdb_id_fits(group_id)) {
        return ERR_INVALID_ARG;
    }
    return sdb_write_user(db, SDB_STMT_DELETE_USER_GROUP, group_id);
}

ErrCode sdb_set_user_guest(ServerDb *db, uint64_t user_id, uint8_t guest_kind) {
    if (db == NULL || user_id == 0 || !sdb_id_fits(user_id) || guest_kind > 2u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_USER_GUEST);
    int rc = sdb_bind_id(stmt, 1, user_id);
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
    int rc = sdb_bind_text(stmt, 1, name);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, token_hash, (int)SDB_TOKEN_HASH_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sdb_bind_id(stmt, 4, global_id);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}
