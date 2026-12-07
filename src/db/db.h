#ifndef CLACK_DB_DB_H
#define CLACK_DB_DB_H

#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/str.h"

// The client's local cache of one hub account (schema: documentation/db_schema.md).
// Every query is a prepared statement with bound parameters; SQL text is
// never assembled at runtime.
//
// Threading: a DbContext must only be used by one thread at a time. In the
// app it is used by the main thread during startup (directory and unread
// counts) and then handed to the Store thread for the rest of the run.
//
// Every row read back is re-validated: the file is outside our control.

#define DB_MAX_NAME_BYTES   32u    // Matches PROTO_MAX_NAME_BYTES.
#define DB_MAX_BODY_BYTES   8192u  // Matches PROTO_MAX_TEXT_BYTES.
#define DB_MAX_SERVER_BYTES 300u   // "host:port".
#define DB_TOKEN_BYTES      32u

typedef struct DbContext DbContext;

typedef struct {
    uint64_t id;
    StrSlice name;
} DbUser;

typedef struct {
    uint64_t id;
    StrSlice name;
    uint64_t last_read_id;
    uint64_t last_message_id;  // Newest id stored locally (sync watermark).
    uint64_t last_reaction_seq;  // Newest reaction change stored (sync watermark).
    uint32_t unread_count;     // Messages after last_read_id not written by us.
} DbChannel;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t author_id;
    StrSlice author_name;  // From the users table; empty if unknown.
    StrSlice body;         // May be empty only when has_attachment.
    int64_t sent_at_ms;
    bool has_attachment;
    Attachment attachment;
} DbMessage;

// Which slice of a channel a page query returns.
typedef enum {
    DB_PAGE_LATEST,  // The newest `limit` messages.
    DB_PAGE_BEFORE,  // The `limit` messages just older than anchor_id.
    DB_PAGE_AFTER,   // The `limit` messages just newer than anchor_id.
} DbPageKind;

// The account this file belongs to. A file is bound to one (server, user)
// pair, because ids are only meaningful on the hub that issued them.
typedef struct {
    char server[DB_MAX_SERVER_BYTES + 1];
    char user_name[DB_MAX_NAME_BYTES + 1];
    uint64_t user_id;              // 0 until the first WELCOME.
    bool has_token;
    uint8_t token[DB_TOKEN_BYTES];  // SECRET. Part 5 moves this to the OS keychain.
} DbSession;

// A custom emote (Part 4). Names are validated with emote_name_is_valid.
typedef struct {
    uint64_t id;
    uint64_t creator_id;
    StrSlice name;
    const uint8_t *sha256;  // ATTACH_SHA256_BYTES
    uint64_t size;
} DbEmote;

// One reaction name on one message, aggregated over users.
typedef struct {
    uint64_t message_id;
    StrSlice name;
    uint32_t count;
    bool is_mine;  // The local user is one of them.
} DbReactionSummary;

// Slices are only valid for the duration of the callback.
typedef void (*DbUserVisitor)(const DbUser *user, void *userdata);
typedef void (*DbChannelVisitor)(const DbChannel *channel, void *userdata);
typedef void (*DbMemberVisitor)(uint64_t channel_id, uint64_t user_id, void *userdata);
typedef void (*DbMessageVisitor)(const DbMessage *msg, void *userdata);
typedef void (*DbEmoteVisitor)(const DbEmote *emote, void *userdata);
typedef void (*DbReactionVisitor)(const DbReactionSummary *reaction, void *userdata);

// Opens (or creates) the database file, applies migrations and restricts the
// file to the current user (it holds the session token).
ErrCode db_open(const char *path, DbContext **out_db);
void db_close(DbContext **db);

ErrCode db_begin(DbContext *db);
ErrCode db_commit(DbContext *db);

// --- Writes ---
ErrCode db_upsert_user(DbContext *db, uint64_t id, StrSlice name);
ErrCode db_upsert_channel(DbContext *db, uint64_t id, StrSlice name);
ErrCode db_insert_member(DbContext *db, uint64_t channel_id, uint64_t user_id);
// Duplicate ids are ignored (*out_is_new = false), never stored twice.
ErrCode db_insert_message(DbContext *db, const DbMessage *msg, int64_t received_at_ms,
                          bool *out_is_new);
// Only ever moves forward.
ErrCode db_set_last_read(DbContext *db, uint64_t channel_id, uint64_t message_id);

// --- Reads ---
ErrCode db_load_users(DbContext *db, DbUserVisitor visit, void *userdata);
// self_user_id: messages by this user never count as unread.
ErrCode db_load_channels(DbContext *db, uint64_t self_user_id, DbChannelVisitor visit, void *userdata);
ErrCode db_load_members(DbContext *db, DbMemberVisitor visit, void *userdata);
// Visits one page in ascending id order.
ErrCode db_load_page(DbContext *db, uint64_t channel_id, DbPageKind kind, uint64_t anchor_id,
                     uint32_t limit, DbMessageVisitor visit, void *userdata);

// --- Emotes and reactions (Part 4) ---
ErrCode db_upsert_emote(DbContext *db, const DbEmote *emote);
ErrCode db_load_emotes(DbContext *db, DbEmoteVisitor visit, void *userdata);
// Records one reaction change. A change older than the stored one (lower
// seq) is ignored, so live and backfilled copies can arrive in any order.
ErrCode db_apply_reaction(DbContext *db, uint64_t channel_id, uint64_t message_id, uint64_t user_id,
                          StrSlice name, bool is_active, uint64_t seq);
// Active reactions on messages first_id..last_id of a channel, grouped by
// (message, name), messages ascending, names in the order first used.
ErrCode db_load_reactions(DbContext *db, uint64_t channel_id, uint64_t first_id, uint64_t last_id,
                          uint64_t self_user_id, DbReactionVisitor visit, void *userdata);

// --- Session ---
// ERR_NOT_FOUND when the file has no session yet.
ErrCode db_load_session(DbContext *db, DbSession *out_session);
ErrCode db_save_session(DbContext *db, const DbSession *session);

#endif
