#include "features/media/db_emoji.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

static const SdbStmtSql SDB_EMOJI_SQL[] = {
    {SDB_STMT_LOAD_EMOTES,
     "SELECT id, name, sha, size, creator_id FROM emotes ORDER BY id;"},
    {SDB_STMT_INSERT_EMOTE,
     "INSERT INTO emotes (name, sha, size, creator_id, created_at_ms) VALUES (?1, ?2, ?3, ?4, ?5);"},
    {SDB_STMT_REACTION_ACTIVE,
     "SELECT is_active FROM reactions WHERE message_id = ?1 AND user_id = ?2 AND name = ?3;"},
    {SDB_STMT_REACTION_NAMES,
     "SELECT COUNT(DISTINCT name), COALESCE(MAX(name = ?2), 0) FROM reactions "
     "WHERE message_id = ?1 AND is_active = 1;"},
    {SDB_STMT_SET_REACTION,
     "INSERT INTO reactions (message_id, user_id, name, channel_id, is_active, seq) "
     "VALUES (?1, ?2, ?3, ?4, ?5, ?6) "
     "ON CONFLICT (message_id, user_id, name) DO UPDATE SET is_active = excluded.is_active,"
     " seq = excluded.seq;"},
    {SDB_STMT_MAX_REACTION_SEQ,
     "SELECT COALESCE(MAX(seq), 0) FROM reactions;"},
    {SDB_STMT_REACTIONS_AFTER,
     "SELECT seq, message_id, user_id, name, is_active FROM reactions "
     "WHERE channel_id = ?1 AND seq > ?2 ORDER BY seq LIMIT ?3;"},
    {SDB_STMT_DELETE_EMOTE,
     "DELETE FROM emotes WHERE id = ?1;"},
    {SDB_STMT_RENAME_EMOTE,
     "UPDATE emotes SET name = ?2 WHERE id = ?1;"},
};

const SdbStmtTable SDB_TABLE_EMOJI = {SDB_EMOJI_SQL, sizeof(SDB_EMOJI_SQL) / sizeof(SDB_EMOJI_SQL[0])};

ErrCode sdb_load_emotes(ServerDb *db, SdbEmoteVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_EMOTES);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const void *sha = sqlite3_column_blob(stmt, 2);
        if (sha == NULL || sqlite3_column_bytes(stmt, 2) != (int)ATTACH_SHA256_BYTES) {
            LOG_WARN("skipping emote row with a malformed digest");
            continue;
        }
        SdbEmote emote = {
            .id = sdb_column_id(stmt, 0),
            .name = sdb_column_text(stmt, 1),
            .sha256 = sha,
            .size = sdb_column_u64(stmt, 3),
            .creator_id = sdb_column_id(stmt, 4),
        };
        visit(&emote, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_insert_emote(ServerDb *db, StrSlice name, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                         uint64_t creator_id, int64_t now_ms, uint64_t *out_id) {
    if (db == NULL || sha256 == NULL || out_id == NULL || !sdb_text_fits(name) || !sdb_id_fits(size) ||
        !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_EMOTE);
    int rc = sqlite3_bind_text(stmt, 1, name.ptr, (int)name.len, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)size);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, now_ms);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

ErrCode sdb_reaction_is_active(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,
                               bool *out_active) {
    if (db == NULL || out_active == NULL || !sdb_id_fits(message_id) || !sdb_id_fits(user_id) ||
        !sdb_text_fits(name)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REACTION_ACTIVE);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)message_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 3, name.ptr, (int)name.len, SQLITE_TRANSIENT);
    }
    if (rc != SQLITE_OK) {
        return ERR_DB;
    }
    rc = sqlite3_step(stmt);
    *out_active = (rc == SQLITE_ROW) && sqlite3_column_int(stmt, 0) == 1;
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_reaction_names(ServerDb *db, uint64_t message_id, StrSlice name, uint32_t *out_distinct,
                           bool *out_has_name) {
    if (db == NULL || out_distinct == NULL || out_has_name == NULL || !sdb_id_fits(message_id) ||
        !sdb_text_fits(name)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REACTION_NAMES);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)message_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 2, name.ptr, (int)name.len, SQLITE_TRANSIENT);
    }
    if (rc != SQLITE_OK) {
        return ERR_DB;
    }
    rc = sqlite3_step(stmt);
    bool is_row = (rc == SQLITE_ROW);
    sqlite3_int64 distinct = is_row ? sqlite3_column_int64(stmt, 0) : 0;
    *out_distinct = (distinct > 0 && distinct < (sqlite3_int64)UINT32_MAX) ? (uint32_t)distinct : 0u;
    *out_has_name = is_row && sqlite3_column_int(stmt, 1) == 1;
    sqlite3_reset(stmt);
    return is_row ? ERR_OK : ERR_DB;
}

ErrCode sdb_set_reaction(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,
                         uint64_t channel_id, bool is_active, uint64_t seq) {
    if (db == NULL || !sdb_id_fits(message_id) || !sdb_id_fits(user_id) || !sdb_text_fits(name) ||
        !sdb_id_fits(channel_id) || !sdb_id_fits(seq)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_SET_REACTION);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)message_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, 3, name.ptr, (int)name.len, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)channel_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 5, is_active ? 1 : 0);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 6, (sqlite3_int64)seq);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_max_reaction_seq(ServerDb *db, uint64_t *out_seq) {
    if (db == NULL || out_seq == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MAX_REACTION_SEQ);
    int rc = sqlite3_step(stmt);
    *out_seq = (rc == SQLITE_ROW) ? sdb_column_u64(stmt, 0) : 0u;
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW) ? ERR_OK : ERR_DB;
}

ErrCode sdb_visit_reactions_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                  SdbReactionVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(after_seq)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_REACTIONS_AFTER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)after_seq);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    if (rc != SQLITE_OK) {
        return ERR_DB;
    }
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbReaction reaction = {
            .seq = sdb_column_u64(stmt, 0),
            .message_id = sdb_column_id(stmt, 1),
            .user_id = sdb_column_id(stmt, 2),
            .name = sdb_column_text(stmt, 3),
            .is_active = sqlite3_column_int(stmt, 4) == 1,
        };
        if (!visit(&reaction, userdata)) {
            rc = SQLITE_DONE;
            break;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_delete_emote(ServerDb *db, uint64_t emote_id) {
    if (db == NULL || !sdb_id_fits(emote_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_DELETE_EMOTE);
    return sdb_step_write(db, stmt, sdb_bind_id(stmt, 1, emote_id), NULL);
}

ErrCode sdb_rename_emote(ServerDb *db, uint64_t emote_id, StrSlice name) {
    if (db == NULL || !sdb_id_fits(emote_id) || name.len == 0 || !sdb_text_fits(name)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_RENAME_EMOTE);
    int rc = sdb_bind_id(stmt, 1, emote_id);
    if (rc == SQLITE_OK) {
        rc = sdb_bind_text(stmt, 2, name);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}
