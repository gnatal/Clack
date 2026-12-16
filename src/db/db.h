#ifndef CLACK_DB_DB_H
#define CLACK_DB_DB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "db/search_query.h"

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

// --- Encryption at rest (Part 10) ---
// The page transform comes from crypto/ through these callbacks so db/
// never depends on crypto/ (CLAUDE.md §2); app.c wires them together.
// Both run in place over one whole page; `seal` writes its nonce and tag
// into the last DB_CIPHER_RESERVE_BYTES, `open` verifies and zeroes them.
// Return false on any failure (wrong key, tampering).
#define DB_CIPHER_PAGE_BYTES    4096u
#define DB_CIPHER_RESERVE_BYTES 40u  // Matches PAGE_CIPHER_RESERVE_BYTES.

typedef bool (*DbPageTransform)(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page,
                                size_t page_len);

typedef struct {
    DbPageTransform seal;
    DbPageTransform open;
    void *ctx;  // Must outlive every DbContext opened with it.
} DbCipher;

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

typedef enum {
    DB_CHANNEL_NORMAL   = 0,
    DB_CHANNEL_DM       = 1,
    DB_CHANNEL_GROUP_DM = 2,
} DbChannelKind;

typedef struct {
    uint64_t id;
    StrSlice name;
    uint64_t last_read_id;
    uint64_t last_message_id;  // Newest id stored locally (sync watermark).
    uint64_t last_reaction_seq;  // Newest reaction change stored (sync watermark).
    uint32_t unread_count;     // Messages after last_read_id not written by us.
    uint64_t dm_peer_id;       // Direct messages: the other user (0 for a #channel; empty name).
    DbChannelKind kind;        // Part 20: NORMAL, DM, or GROUP_DM.
} DbChannel;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t author_id;
    StrSlice author_name;  // From the users table; empty if unknown.
    StrSlice body;         // May be empty when has_attachment or is_deleted.
    int64_t sent_at_ms;
    bool has_attachment;
    Attachment attachment;
    // Part 12 (protocol v11): threads, edits, and tombstones.
    uint64_t parent_id;          // 0 = top-level; non-zero = thread reply.
    bool broadcast_to_channel;   // Thread reply also shown in main channel feed.
    uint32_t reply_count;        // Direct replies to this root message.
    int64_t last_reply_at_ms;    // Timestamp of newest reply (0 when none).
    int64_t edited_at_ms;        // 0 when never edited.
    bool is_deleted;             // True = tombstone (body and FTS5 purged).
} DbMessage;

// Part 12: persisted composer draft per (channel_id, parent_id).
typedef struct {
    uint64_t channel_id;
    uint64_t parent_id;  // 0 = channel composer; non-zero = thread composer.
    StrSlice body;
    int64_t updated_at_ms;
} DbDraft;

// Part 12: offline compose queue item persisted in encrypted local SQLite.
typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t parent_id;
    bool broadcast_to_channel;
    uint8_t msg_kind;            // ProtoMsgKind (0=POST, 1=EDIT, 2=DELETE).
    uint64_t target_message_id;
    uint64_t client_nonce;
    StrSlice body;
    int64_t created_at_ms;
} DbOutboxItem;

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
typedef void (*DbDraftVisitor)(const DbDraft *draft, void *userdata);
typedef void (*DbOutboxVisitor)(const DbOutboxItem *item, void *userdata);

// Opens (or creates) the database file, applies migrations and restricts the
// file to the current user (it holds the session token). Plaintext: used by
// tests and tools; the app uses db_open_encrypted.
ErrCode db_open(const char *path, DbContext **out_db);
// Part 10: every page of the file, its WAL and its journal is sealed by
// `cipher`; temp files never touch the disk. A pre-Part-10 plaintext file at
// `path` is converted first (the original is left untouched on failure).
// ERR_CRYPTO: the file exists but this key cannot open it.
ErrCode db_open_encrypted(const char *path, const DbCipher *cipher, DbContext **out_db);
// Removes the file and its -wal/-shm (a cache whose key is gone is useless;
// the hub resends history). Missing files are not an error.
ErrCode db_delete_files(const char *path);
void db_close(DbContext **db);

ErrCode db_begin(DbContext *db);
ErrCode db_commit(DbContext *db);

// --- Writes ---
ErrCode db_upsert_user(DbContext *db, uint64_t id, StrSlice name);
ErrCode db_upsert_channel(DbContext *db, uint64_t id, StrSlice name);
// A direct-message channel with `peer_id` (our own id for notes to self).
ErrCode db_upsert_dm(DbContext *db, uint64_t id, uint64_t peer_id);
ErrCode db_upsert_group_dm(DbContext *db, uint64_t id);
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
ErrCode db_delete_emote(DbContext *db, uint64_t emote_id);  // Part 21.
ErrCode db_load_emotes(DbContext *db, DbEmoteVisitor visit, void *userdata);
// Records one reaction change. A change older than the stored one (lower
// seq) is ignored, so live and backfilled copies can arrive in any order.
ErrCode db_apply_reaction(DbContext *db, uint64_t channel_id, uint64_t message_id, uint64_t user_id,
                          StrSlice name, bool is_active, uint64_t seq);
// Active reactions on messages first_id..last_id of a channel, grouped by
// (message, name), messages ascending, names in the order first used.
ErrCode db_load_reactions(DbContext *db, uint64_t channel_id, uint64_t first_id, uint64_t last_id,
                          uint64_t self_user_id, DbReactionVisitor visit, void *userdata);

// --- Group channels and local search (Part 10) ---
#define DB_SENDER_CHAIN_BYTES  32u   // Matches SK_CHAIN_KEY_BYTES.
#define DB_SENDER_KEEP_EPOCHS  32u   // Receiver chains kept per (channel, sender); = hub mailbox depth.
#define DB_SEARCH_MAX_QUERY    256u  // Bytes of user input.
#define DB_SEARCH_MAX_RESULTS  200u

// One receiver chain of a group sender: the next message key to derive.
// SECRET: chain_key decrypts that sender's later messages in this epoch.
typedef struct {
    uint64_t channel_id;
    uint64_t sender_id;
    uint32_t epoch;
    uint32_t iteration;
    uint8_t chain_key[DB_SENDER_CHAIN_BYTES];
} DbSenderKey;

typedef void (*DbSenderKeyVisitor)(const DbSenderKey *key, void *userdata);

// We were removed from (or left) a channel: drops it with its history,
// reactions, members and group keys.
ErrCode db_delete_channel(DbContext *db, uint64_t channel_id);
// Someone else left: drops their membership and their receiver chains there.
ErrCode db_delete_member(DbContext *db, uint64_t channel_id, uint64_t user_id);
// Stores or advances one chain (never moves it backwards), then keeps only
// the DB_SENDER_KEEP_EPOCHS most recently installed epochs of that sender.
ErrCode db_save_sender_key(DbContext *db, const DbSenderKey *key, int64_t installed_at_ms);
ErrCode db_load_sender_keys(DbContext *db, DbSenderKeyVisitor visit, void *userdata);
ErrCode db_delete_sender_keys(DbContext *db, uint64_t channel_id, uint64_t sender_id);
// Full-text search over every stored message, newest first; msg->channel_id
// is set, attachments are not loaded. The query is plain words (each matched
// as a token, the last also as a prefix): never FTS syntax, never SQL.
// ERR_INVALID_ARG for an empty, oversized or non-UTF-8 query.
ErrCode db_search_messages(DbContext *db, StrSlice query, uint32_t limit, DbMessageVisitor visit,
                           void *userdata);
// Part 18: structured Power Search with modifiers (from:, in:, before:, after:,
// has:link, has:file, has:reaction, is:pinned, quoted phrases) and sort order.
ErrCode db_search_messages_structured(DbContext *db, const SearchQuery *query, uint32_t limit,
                                      DbMessageVisitor visit, void *userdata);
// Part 18: list shared files across channels, optionally filtered by SearchQuery
// (from:, in:, file_kind_filter, and/or filename/body FTS text).
ErrCode db_list_files(DbContext *db, const SearchQuery *filter, uint32_t limit,
                      DbMessageVisitor visit, void *userdata);

// --- Threads, edit/delete, drafts, and offline outbox (Part 12) ---
// Updates body & edited_at_ms ONLY if author_id matches and not deleted.
// Updates the FTS5 index immediately via trigger.
ErrCode db_edit_message(DbContext *db, uint64_t message_id, uint64_t author_id, StrSlice new_body,
                        int64_t edited_at_ms, bool *out_updated);
// Replaces message with a deletion tombstone ONLY if author_id matches,
// purging body & attachment plaintext from both `messages` and `messages_fts`.
ErrCode db_delete_message(DbContext *db, uint64_t message_id, uint64_t author_id, bool *out_deleted);
// Looks up a stored message's author_id and parent_id (for client-side edit/delete auth).
ErrCode db_get_message_info(DbContext *db, uint64_t message_id, bool *out_found,
                            uint64_t *out_author_id, uint64_t *out_parent_id, bool *out_deleted);
// Loads a root message and its thread replies in ascending id order.
ErrCode db_load_thread_replies(DbContext *db, uint64_t channel_id, uint64_t parent_id,
                               uint32_t limit, DbMessageVisitor visit, void *userdata);
// Loads root messages of threads the user started, replied to, or followed,
// ordered by latest reply descending.
ErrCode db_load_threads(DbContext *db, uint64_t self_user_id, uint32_t limit,
                        DbMessageVisitor visit, void *userdata);
ErrCode db_follow_thread(DbContext *db, uint64_t channel_id, uint64_t parent_id, bool follow);
// Saves (or deletes when body.len == 0) a per-channel / per-thread draft.
ErrCode db_save_draft(DbContext *db, uint64_t channel_id, uint64_t parent_id, StrSlice body,
                      int64_t updated_at_ms);
ErrCode db_load_drafts(DbContext *db, DbDraftVisitor visit, void *userdata);
// Persists an offline composed message for deterministic FIFO flush on reconnect.
ErrCode db_outbox_enqueue(DbContext *db, const DbOutboxItem *item, uint64_t *out_id);
ErrCode db_outbox_load(DbContext *db, DbOutboxVisitor visit, void *userdata);
ErrCode db_outbox_remove(DbContext *db, uint64_t client_nonce);

// --- Pins & read cursors (Part 14A, db_pins.c) ---
typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t pinned_by;
    int64_t pinned_at_ms;
} DbPin;
typedef void (*DbPinVisitor)(const DbPin *pin, void *userdata);

ErrCode db_set_pin(DbContext *db, const DbPin *pin, bool is_pinned);
// Before a bootstrap re-sends every pin.
ErrCode db_clear_pins(DbContext *db);
ErrCode db_load_pins(DbContext *db, DbPinVisitor visit, void *userdata);
// The channel's pinned messages that are stored locally, newest pin first.
ErrCode db_load_pinned_messages(DbContext *db, uint64_t channel_id, uint32_t limit, DbMessageVisitor visit,
                                void *userdata);
// Sets the read cursor exactly (it may move backward: "Mark unread").
ErrCode db_set_read_cursor(DbContext *db, uint64_t channel_id, uint64_t last_read_id);
// Messages after `last_read_id` written by someone other than self.
ErrCode db_count_unread(DbContext *db, uint64_t channel_id, uint64_t last_read_id, uint64_t self_user_id,
                        uint32_t *out_count);

// --- Part 14B: Bookmarks ("Later"), Reminders, Scheduled Drafts, Personal Sync ---

#define DB_BOOKMARK_PREVIEW_MAX  256u
#define DB_REMINDER_TEXT_MAX     256u
#define DB_SCHEDULED_BODY_MAX    4096u
#define DB_MAX_BOOKMARKS         256u
#define DB_MAX_REMINDERS         128u
#define DB_MAX_SCHEDULED_DRAFTS  64u

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    int64_t saved_at_ms;
    int64_t due_at_ms;
    uint8_t status;  // 0=in_progress, 1=completed, 2=archived
    char preview[DB_BOOKMARK_PREVIEW_MAX + 1];
} DbBookmark;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t message_id;
    int64_t remind_at_ms;
    int64_t created_at_ms;
    uint8_t state;  // 0=pending, 1=done
    char text[DB_REMINDER_TEXT_MAX + 1];
} DbReminder;

typedef struct {
    uint64_t scheduled_id;
    uint64_t channel_id;
    int64_t deliver_at_ms;
    char body[DB_SCHEDULED_BODY_MAX + 1];
    size_t body_len;
} DbScheduledDraft;

typedef void (*DbBookmarkVisitor)(const DbBookmark *bookmark, void *userdata);
typedef void (*DbReminderVisitor)(const DbReminder *reminder, void *userdata);
typedef void (*DbScheduledDraftVisitor)(const DbScheduledDraft *draft, void *userdata);

ErrCode db_upsert_bookmark(DbContext *db, const DbBookmark *b);
ErrCode db_delete_bookmark(DbContext *db, uint64_t message_id);
ErrCode db_clear_bookmarks(DbContext *db);
ErrCode db_load_bookmarks(DbContext *db, uint32_t limit, DbBookmarkVisitor visit, void *userdata);

ErrCode db_upsert_reminder(DbContext *db, const DbReminder *r);
ErrCode db_delete_reminder(DbContext *db, uint64_t id);
ErrCode db_clear_reminders(DbContext *db);
ErrCode db_load_reminders(DbContext *db, uint32_t limit, DbReminderVisitor visit, void *userdata);

ErrCode db_upsert_scheduled_draft(DbContext *db, const DbScheduledDraft *d);
ErrCode db_delete_scheduled_draft(DbContext *db, uint64_t scheduled_id);
ErrCode db_load_scheduled_drafts(DbContext *db, uint32_t limit, DbScheduledDraftVisitor visit,
                                 void *userdata);

ErrCode db_get_personal_sync_version(DbContext *db, uint64_t *out_version);
ErrCode db_set_personal_sync_version(DbContext *db, uint64_t version);

// --- Part 15: notification settings and the Activity feed ---

#define DB_ACTIVITY_PREVIEW_MAX 200u
#define DB_MAX_ACTIVITY         200u  // Older entries are trimmed on insert.
#define DB_NOTIFY_LEVEL_MAX     3u    // NotifyLevel (ui/notify_rules.h) is 0..3.

typedef struct {
    uint64_t channel_id;
    uint8_t notify_level;  // 0..DB_NOTIFY_LEVEL_MAX.
    bool is_muted;
} DbChannelPrefs;

typedef enum {
    DB_ACTIVITY_MENTION  = 0,  // @name, @group, @here/@channel.
    DB_ACTIVITY_KEYWORD  = 1,
    DB_ACTIVITY_DM       = 2,
    DB_ACTIVITY_REPLY    = 3,  // In a followed thread.
    DB_ACTIVITY_REACTION = 4,  // Reaction added to our message (Part 20).
} DbActivityKind;
#define DB_ACTIVITY_KIND_MAX 4u

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    uint8_t kind;  // DbActivityKind.
    int64_t at_ms;
    bool is_read;
    char preview[DB_ACTIVITY_PREVIEW_MAX + 1];  // UTF-8; decrypted text for E2EE channels.
} DbActivity;

typedef void (*DbChannelPrefsVisitor)(const DbChannelPrefs *prefs, void *userdata);
typedef void (*DbActivityVisitor)(const DbActivity *activity, void *userdata);

ErrCode db_set_channel_prefs(DbContext *db, const DbChannelPrefs *prefs);
ErrCode db_load_channel_prefs(DbContext *db, DbChannelPrefsVisitor visit, void *userdata);
// Keeps the newest DB_MAX_ACTIVITY entries.
ErrCode db_add_activity(DbContext *db, const DbActivity *activity);
// message_id 0 marks everything read.
ErrCode db_mark_activity_read(DbContext *db, uint64_t message_id);
// Newest first.
ErrCode db_load_activity(DbContext *db, uint32_t limit, DbActivityVisitor visit, void *userdata);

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
