#ifndef CLACK_SERVER_SERVER_DB_INTERNAL_H
#define CLACK_SERVER_SERVER_DB_INTERNAL_H

// Shared by server_db.c (schema, messages, blobs, emotes) and
// server_db_account.c (accounts, sessions, profiles, hub keys). Not part of
// the public ServerDb API.

#include <sqlite3.h>

#include "server_db.h"

typedef enum {
    SDB_STMT_LOAD_USERS,
    SDB_STMT_LOAD_CHANNELS,
    SDB_STMT_LOAD_MEMBERS,
    SDB_STMT_INSERT_USER,
    SDB_STMT_INSERT_CHANNEL,
    SDB_STMT_INSERT_DM_CHANNEL,
    SDB_STMT_INSERT_MEMBER,
    SDB_STMT_MESSAGES_AFTER,
    SDB_STMT_INSERT_BLOB,
    SDB_STMT_INSERT_BLOB_OWNER,
    SDB_STMT_BLOB_OWNED,
    SDB_STMT_BLOB_VISIBLE,
    SDB_STMT_LOAD_EMOTES,
    SDB_STMT_INSERT_EMOTE,
    SDB_STMT_REACTION_ACTIVE,
    SDB_STMT_REACTION_NAMES,
    SDB_STMT_SET_REACTION,
    SDB_STMT_MAX_REACTION_SEQ,
    SDB_STMT_REACTIONS_AFTER,
    // Part 5.
    SDB_STMT_META_GET,
    SDB_STMT_META_SET,
    SDB_STMT_PASSWORD_HASH,
    SDB_STMT_SET_PASSWORD,
    SDB_STMT_SET_PROFILE,
    SDB_STMT_SET_AVATAR,
    SDB_STMT_INSERT_SESSION,
    SDB_STMT_FIND_SESSION,
    SDB_STMT_DELETE_SESSION,
    SDB_STMT_REFRESH_SESSION,
    SDB_STMT_DELETE_USER_SESSIONS,
    SDB_STMT_USER_ID_BY_NAME,
    SDB_STMT_SET_RESET,
    SDB_STMT_FIND_RESET,
    SDB_STMT_DELETE_RESET,
    SDB_STMT_PRUNE_EXPIRED,
    SDB_STMT_PRUNE_USER_SESSIONS,
    SDB_STMT_BLOB_REFERENCED,
    SDB_STMT_DELETE_BLOB_OWNERS,
    SDB_STMT_DELETE_BLOB,
    // Part 8: segment log integration (channel blob visibility + quota boot).
    SDB_STMT_INSERT_CHANNEL_BLOB,
    SDB_STMT_MAX_MESSAGE_ID,
    SDB_STMT_LOAD_USER_BLOB_BYTES,
    // Part 9: E2EE public identity key directory.
    SDB_STMT_SET_USER_E2EE_KEY,
    // Part 10: membership removal & Sender Key distribution mailbox.
    SDB_STMT_DELETE_MEMBER,
    SDB_STMT_PUT_SENDER_KEY,
    SDB_STMT_PRUNE_SENDER_KEYS,
    SDB_STMT_NEXT_SENDER_KEY,
    SDB_STMT_DELETE_MEMBER_SENDER_KEYS,
    // Part 12 (protocol v11): zero-knowledge thread & edit/delete metadata.
    SDB_STMT_INSERT_MSG_META,
    SDB_STMT_GET_MSG_META,
    SDB_STMT_BUMP_THREAD_REPLY,
    SDB_STMT_DEC_THREAD_REPLY,
    SDB_STMT_MARK_MSG_EDITED,
    SDB_STMT_MARK_MSG_DELETED,
    SDB_STMT_RECORD_REDACTED,
    // Part 13 (protocol v12): workspace invites & health.
    SDB_STMT_INSERT_INVITE,
    SDB_STMT_FIND_INVITE,
    SDB_STMT_REDEEM_INVITE,
    SDB_STMT_INSERT_REDEMPTION,
    SDB_STMT_REVOKE_INVITE,
    SDB_STMT_REVOKE_INVITE_BY_HASH,
    SDB_STMT_LIST_INVITES,
    SDB_STMT_PING,
    SDB_STMT_BLOB_TOTALS,
    // Part 14A (protocol v13): pins and read cursors.
    SDB_STMT_COUNT_PINS,
    SDB_STMT_INSERT_PIN,
    SDB_STMT_DELETE_PIN,
    SDB_STMT_PINS_AFTER,
    SDB_STMT_SET_READ_CURSOR,
    SDB_STMT_READ_CURSORS_AFTER,
    SDB_STMT_DELETE_MEMBER_CURSOR,
    // Part 14B (protocol v13): scheduled E2EE messages and user bookmarks.
    SDB_STMT_COUNT_USER_SCHEDULED,
    SDB_STMT_INSERT_SCHEDULED,
    SDB_STMT_DELETE_SCHEDULED_OWN,
    SDB_STMT_DELETE_SCHEDULED_BY_ID,
    SDB_STMT_LIST_USER_SCHEDULED,
    SDB_STMT_NEXT_SCHEDULED_DUE,
    SDB_STMT_NEXT_DUE_SCHEDULED,
    SDB_STMT_GET_USER_BOOKMARKS,
    SDB_STMT_SET_USER_BOOKMARKS,
    // Part 15 (protocol v14): profile extras, deletion, groups, TOTP, key backups.
    SDB_STMT_SET_PROFILE_EXTRAS,
    SDB_STMT_DEACTIVATE_USER,
    SDB_STMT_DELETE_USER_MEMBERSHIPS,
    SDB_STMT_DELETE_USER_CURSORS,
    SDB_STMT_DELETE_USER_SCHEDULED,
    SDB_STMT_DELETE_USER_BOOKMARKS,
    SDB_STMT_DELETE_USER_SENDER_KEYS,
    SDB_STMT_LOAD_USER_GROUPS,
    SDB_STMT_INSERT_USER_GROUP,
    SDB_STMT_UPDATE_USER_GROUP,
    SDB_STMT_DELETE_USER_GROUP,
    SDB_STMT_GET_TOTP,
    SDB_STMT_SET_TOTP_PENDING,
    SDB_STMT_UPDATE_TOTP_STATE,
    SDB_STMT_DELETE_TOTP,
    SDB_STMT_DELETE_RECOVERY_CODES,
    SDB_STMT_INSERT_RECOVERY_CODE,
    SDB_STMT_TAKE_RECOVERY_CODE,
    SDB_STMT_GET_KEY_BACKUP,
    SDB_STMT_SET_KEY_BACKUP,
    SDB_STMT_DELETE_KEY_BACKUP,
    // Part 16 (protocol v15): channels, group DMs, documents, sidebar, guests.
    SDB_STMT_INSERT_GROUP_DM,
    SDB_STMT_SET_CHANNEL_NAME,
    SDB_STMT_SET_CHANNEL_TOPIC,
    SDB_STMT_SET_CHANNEL_DESCRIPTION,
    SDB_STMT_SET_CHANNEL_VISIBILITY,
    SDB_STMT_SET_CHANNEL_ARCHIVED,
    SDB_STMT_CONVERT_GROUP_DM,
    SDB_STMT_MARK_CHANNEL_DELETED,
    SDB_STMT_DELETE_CHANNEL_MEMBERS,
    SDB_STMT_DELETE_CHANNEL_PINS,
    SDB_STMT_DELETE_CHANNEL_CURSORS,
    SDB_STMT_DELETE_CHANNEL_SENDER_KEYS,
    SDB_STMT_DELETE_CHANNEL_DOCS,
    SDB_STMT_DELETE_CHANNEL_DOC_OPS,
    SDB_STMT_BUMP_MEMBER_EPOCH,
    SDB_STMT_DOC_INFO,
    SDB_STMT_INSERT_DOC,
    SDB_STMT_BUMP_DOC_OPS,
    SDB_STMT_INSERT_DOC_OP,
    SDB_STMT_DOC_OPS_AFTER,
    SDB_STMT_LOAD_CHANNEL_DOCS,
    SDB_STMT_GET_USER_SIDEBAR,
    SDB_STMT_SET_USER_SIDEBAR,
    SDB_STMT_DELETE_USER_SIDEBAR,
    SDB_STMT_SET_USER_GUEST,
    SDB_STMT_INSERT_REMOTE_USER,
    SDB_STMT_SET_INVITE_GUEST,
    SDB_STMT_INVITE_GUEST,
    SDB_STMT_COUNT,
} SdbStmt;

// Part 21 (protocol v19): administration, moderation, retention and
// compliance statements (SQL in server_db_v16.c).
typedef enum {
    SDB16_LOAD_USER_ADMIN,
    SDB16_SET_ROLE,
    SDB16_SET_BANNED,
    SDB16_CLEAR_BANNED,
    SDB16_SET_QUOTA,
    SDB16_SET_SSO_SUBJECT,
    SDB16_USER_BY_SSO_SUBJECT,
    SDB16_COUNT_SESSIONS,
    SDB16_LOAD_CHANNEL_POLICIES,
    SDB16_SET_POSTING,
    SDB16_LOAD_MANAGERS,
    SDB16_ADD_MANAGER,
    SDB16_REMOVE_MANAGER,
    SDB16_DELETE_EMOTE,
    SDB16_RENAME_EMOTE,
    SDB16_AUDIT_LAST,
    SDB16_AUDIT_INSERT,
    SDB16_AUDIT_AFTER,
    SDB16_AUDIT_BEFORE,
    SDB16_INSERT_REPORT,
    SDB16_REPORT_BRIEF,
    SDB16_REPORTS_AFTER,
    SDB16_RESOLVE_REPORT,
    SDB16_COUNT_OPEN_REPORTS,
    SDB16_LOAD_RETENTION,
    SDB16_SET_RETENTION,
    SDB16_DELETE_RETENTION,
    SDB16_CHANNEL_BLOB_SHAS,
    SDB16_DELETE_CHANNEL_BLOB,
    SDB16_ORPHAN_BLOBS,
    SDB16_BLOB_OWNERS,
    SDB16_LOAD_BARRIERS,
    SDB16_SET_BARRIER,
    SDB16_CLEAR_BARRIER,
    SDB16_REDACT_MESSAGE,
    SDB16_GET_USER_ROLE,
    SDB16_COUNT,
} Sdb16Stmt;

struct ServerDb {
    sqlite3 *handle;
    sqlite3_stmt *stmts[SDB_STMT_COUNT];
    sqlite3_stmt *stmts16[SDB16_COUNT];
};

// Prepares / finalizes the Part 21 statements (server_db_v16.c).
ErrCode sdb_v16_prepare(ServerDb *db);
void sdb_v16_finalize(ServerDb *db);

// Resets the statement and clears its bindings before handing it out.
sqlite3_stmt *sdb_stmt(ServerDb *db, SdbStmt which);
// Only ever called with compile-time constant SQL.
ErrCode sdb_exec(ServerDb *db, const char *sql);
// Runs a write whose parameters are bound (bind_rc: the last bind's result).
ErrCode sdb_step_write(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, uint64_t *out_id);
StrSlice sdb_column_text(sqlite3_stmt *stmt, int column);
uint64_t sdb_column_id(sqlite3_stmt *stmt, int column);
bool sdb_id_fits(uint64_t id);
bool sdb_text_fits(StrSlice s);

// Fills the Part 5 fields of a LOAD_USERS row (columns 3..11).
void sdb_read_user_profile(sqlite3_stmt *stmt, SdbUser *user);
// Binds a blob, or NULL when empty (server_db_v14.c).
int sdb_bind_blob_or_null(sqlite3_stmt *stmt, int index, ByteSlice bytes);
// Fills the Part 16 fields of a LOAD_CHANNELS row (columns 5..12, server_db_v15.c).
void sdb_read_channel_v15(sqlite3_stmt *stmt, SdbChannel *channel);

#endif
