#ifndef CLACK_DB_DB_INTERNAL_H
#define CLACK_DB_DB_INTERNAL_H

// Shared by db.c, db_secure.c and db_search.c only; never included outside db/.

#include <sqlite3.h>

#include "db/crypt_vfs.h"
#include "db/db.h"

typedef enum {
    DB_STMT_UPSERT_USER,
    DB_STMT_UPSERT_CHANNEL,
    DB_STMT_UPSERT_DM,
    DB_STMT_UPSERT_GROUP_DM,
    DB_STMT_INSERT_MEMBER,
    DB_STMT_INSERT_MESSAGE,
    DB_STMT_SET_LAST_READ,
    DB_STMT_LOAD_USERS,
    DB_STMT_LOAD_CHANNELS,
    DB_STMT_LOAD_MEMBERS,
    DB_STMT_PAGE_LATEST,
    DB_STMT_PAGE_BEFORE,
    DB_STMT_PAGE_AFTER,
    DB_STMT_LOAD_SESSION,
    DB_STMT_SAVE_SESSION,
    DB_STMT_UPSERT_EMOTE,
    DB_STMT_DELETE_EMOTE,  // Part 21: an admin removed it.
    DB_STMT_LOAD_EMOTES,
    DB_STMT_APPLY_REACTION,
    DB_STMT_LOAD_REACTIONS,
    DB_STMT_SET_PROFILE,
    DB_STMT_FORGET_IDENTITY,
    DB_STMT_SET_PEER_IDENTITY,
    // Part 10.
    DB_STMT_SEARCH,
    DB_STMT_DELETE_MEMBER,
    DB_STMT_DELETE_CHANNEL_REACTIONS,
    DB_STMT_DELETE_CHANNEL_MESSAGES,
    DB_STMT_DELETE_CHANNEL_MEMBERS,
    DB_STMT_DELETE_CHANNEL_SENDER_KEYS,
    DB_STMT_DELETE_CHANNEL,
    DB_STMT_SAVE_SENDER_KEY,
    DB_STMT_PRUNE_SENDER_KEYS,
    DB_STMT_LOAD_SENDER_KEYS,
    DB_STMT_DELETE_SENDER_KEYS,
    // Part 12: threads, edit/delete, drafts, and offline outbox.
    DB_STMT_BUMP_PARENT_REPLY,
    DB_STMT_DEC_PARENT_REPLY,
    DB_STMT_EDIT_MESSAGE,
    DB_STMT_DELETE_MESSAGE,
    DB_STMT_GET_MESSAGE_INFO,
    DB_STMT_LOAD_THREAD_REPLIES,
    DB_STMT_LOAD_THREADS,
    DB_STMT_FOLLOW_THREAD,
    DB_STMT_UNFOLLOW_THREAD,
    DB_STMT_SAVE_DRAFT,
    DB_STMT_DELETE_DRAFT,
    DB_STMT_LOAD_DRAFTS,
    DB_STMT_OUTBOX_ENQUEUE,
    DB_STMT_OUTBOX_LOAD,
    DB_STMT_OUTBOX_REMOVE,
    DB_STMT_DELETE_CHANNEL_DRAFTS,
    DB_STMT_DELETE_CHANNEL_OUTBOX,
    DB_STMT_DELETE_CHANNEL_FOLLOWS,
    // Part 14A: pins, exact read cursors and unread recounts.
    DB_STMT_SET_READ_CURSOR,
    DB_STMT_COUNT_UNREAD,
    DB_STMT_UPSERT_PIN,
    DB_STMT_DELETE_PIN,
    DB_STMT_CLEAR_PINS,
    DB_STMT_LOAD_PINS,
    DB_STMT_LOAD_PINNED_MESSAGES,
    // Part 14B: bookmarks, reminders, scheduled drafts, personal sync metadata.
    DB_STMT_UPSERT_BOOKMARK,
    DB_STMT_DELETE_BOOKMARK,
    DB_STMT_CLEAR_BOOKMARKS,
    DB_STMT_LOAD_BOOKMARKS,
    DB_STMT_UPSERT_REMINDER,
    DB_STMT_DELETE_REMINDER,
    DB_STMT_CLEAR_REMINDERS,
    DB_STMT_LOAD_REMINDERS,
    DB_STMT_UPSERT_SCHEDULED_DRAFT,
    DB_STMT_DELETE_SCHEDULED_DRAFT,
    DB_STMT_LOAD_SCHEDULED_DRAFTS,
    DB_STMT_GET_PERSONAL_SYNC_VER,
    DB_STMT_SET_PERSONAL_SYNC_VER,
    // Part 15: channel notification settings and the Activity feed.
    DB_STMT_UPSERT_CHANNEL_PREFS,
    DB_STMT_LOAD_CHANNEL_PREFS,
    DB_STMT_INSERT_ACTIVITY,
    DB_STMT_TRIM_ACTIVITY,
    DB_STMT_MARK_ACTIVITY_READ,
    DB_STMT_MARK_ALL_ACTIVITY_READ,
    DB_STMT_LOAD_ACTIVITY,
    DB_STMT_COUNT,
} DbStmt;

struct DbContext {
    sqlite3 *handle;
    sqlite3_stmt *stmts[DB_STMT_COUNT];
    CryptVfs *vfs;  // Part 10: NULL for a plaintext file. Freed after handle.
};

// SQL text for every statement (db.c), prepared once at open.
extern const char *const DB_SQL[DB_STMT_COUNT];

// Only ever called with compile-time constant SQL.
ErrCode db_exec(DbContext *db, const char *sql);
ErrCode db_configure(DbContext *db);
ErrCode db_migrate(DbContext *db);
ErrCode db_prepare_statements(DbContext *db);

// Reset + cleared bindings, ready to bind.
sqlite3_stmt *db_stmt(DbContext *db, DbStmt which);
StrSlice db_column_text(sqlite3_stmt *stmt, int column);
uint64_t db_column_id(sqlite3_stmt *stmt, int column);
bool db_id_fits(uint64_t id);
bool db_text_is_sane(StrSlice s, size_t max_len, bool allow_empty);
ErrCode db_bind_id(sqlite3_stmt *stmt, int index, uint64_t id);
ErrCode db_bind_text(sqlite3_stmt *stmt, int index, StrSlice text);
ErrCode db_bind_optional_blob(sqlite3_stmt *stmt, int index, bool is_set, const uint8_t *bytes, size_t len);
ErrCode db_step_write(DbContext *db, sqlite3_stmt *stmt, ErrCode bind_err, bool *out_changed);
void db_visit_message_row(sqlite3_stmt *stmt, uint64_t channel_id_override, DbMessageVisitor visit,
                          void *userdata);

#endif
