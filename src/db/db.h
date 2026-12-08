#ifndef CLACK_DB_DB_H
#define CLACK_DB_DB_H

#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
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
#define DB_LEGACY_TOKEN_BYTES   32u   // Matches PROTO_LEGACY_TOKEN_BYTES.
#define DB_IDENTITY_BYTES       32u   // Matches AUTH_IDENTITY_PUBLIC_BYTES.
#define DB_E2EE_PK_BYTES        32u   // Matches E2EE_ED25519_PK_BYTES / E2EE_X25519_PK_BYTES.
#define DB_E2EE_SIG_BYTES       64u   // Matches E2EE_SIG_BYTES.
#define DB_E2EE_SEALED_ID_BYTES 154u  // Matches E2EE_SEALED_IDENTITY_BYTES.

typedef struct DbContext DbContext;

// Peer E2EE identity bundle + TOFU pin state persisted per user (Part 9).
typedef struct {
    uint64_t user_id;
    bool has_key;
    uint8_t ed25519_pk[DB_E2EE_PK_BYTES];
    uint8_t x25519_pk[DB_E2EE_PK_BYTES];
    uint8_t signature[DB_E2EE_SIG_BYTES];
    bool has_pin;
    uint8_t pinned_ed25519_pk[DB_E2EE_PK_BYTES];
    bool key_changed;
} DbPeerIdentity;

typedef struct {
    uint64_t id;
    StrSlice name;
    // Part 5. Revision 0: no profile received yet. Re-validated when read.
    uint64_t profile_rev;
    StrSlice display_name;
    StrSlice status;
    StrSlice bio;
    AvatarPair avatar;
    // Part 9: peer E2EE identity & TOFU pin.
    DbPeerIdentity e2ee;
} DbUser;

// A user's profile as the hub announced it (PACKET_PROFILE).
typedef struct {
    uint64_t user_id;
    uint64_t revision;
    char display_name[PROFILE_MAX_DISPLAY_NAME_BYTES + 1];
    char status[PROFILE_MAX_STATUS_BYTES + 1];
    char bio[PROFILE_MAX_BIO_BYTES + 1];
    AvatarPair avatar;
} DbProfile;

typedef struct {
    uint64_t id;
    StrSlice name;
    uint64_t last_read_id;
    uint64_t last_message_id;  // Newest id stored locally (sync watermark).
    uint64_t last_reaction_seq;  // Newest reaction change stored (sync watermark).
    uint32_t unread_count;     // Messages after last_read_id not written by us.
    uint64_t dm_peer_id;       // Direct messages: the other user (0 for a #channel; empty name).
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
//
// Session tokens are NOT here: they live in the OS keychain (Part 5). The
// only secret left is the random token a pre-v5 hub issued, kept until it
// has been used once to set the account's first password, then cleared.
typedef struct {
    char server[DB_MAX_SERVER_BYTES + 1];
    char user_name[DB_MAX_NAME_BYTES + 1];
    uint64_t user_id;              // 0 until the first WELCOME.
    bool has_legacy_token;
    uint8_t legacy_token[DB_LEGACY_TOKEN_BYTES];  // SECRET.
    // The hub's identity key, pinned on first contact (trust on first use).
    bool has_hub_identity;
    uint8_t hub_identity[DB_IDENTITY_BYTES];
    // Part 9: Argon2id + XChaCha20-Poly1305 encrypted device identity blob (never plaintext).
    bool has_e2ee_sealed_identity;
    uint8_t e2ee_sealed_identity[DB_E2EE_SEALED_ID_BYTES];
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
// A direct-message channel with `peer_id` (our own id for notes to self).
ErrCode db_upsert_dm(DbContext *db, uint64_t id, uint64_t peer_id);
ErrCode db_insert_member(DbContext *db, uint64_t channel_id, uint64_t user_id);
// Duplicate ids are ignored (*out_is_new = false), never stored twice.
ErrCode db_insert_message(DbContext *db, const DbMessage *msg, int64_t received_at_ms,
                          bool *out_is_new);
// Only ever moves forward.
ErrCode db_set_last_read(DbContext *db, uint64_t channel_id, uint64_t message_id);
// Applied only if newer than the stored revision (and the user row exists).
ErrCode db_set_profile(DbContext *db, const DbProfile *profile);
// Part 9: stores peer E2EE public bundle and TOFU pin state.
ErrCode db_set_peer_identity(DbContext *db, const DbPeerIdentity *peer);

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
// Writes every field: a session saved without its legacy token clears it,
// and one saved without an identity keeps the pinned one (never unpinned
// by accident; see db_forget_hub_identity).
ErrCode db_save_session(DbContext *db, const DbSession *session);
// The person chose to trust a hub whose key changed.
ErrCode db_forget_hub_identity(DbContext *db);

#endif
