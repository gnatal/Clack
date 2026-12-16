#ifndef CLACK_SERVER_SERVER_DB_H
#define CLACK_SERVER_SERVER_DB_H

#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/err.h"
#include "core/profile.h"
#include "core/str.h"
#include "crypto/e2ee.h"

// The hub's authoritative store (schema in documentation/db_schema.md). Every query is
// a prepared statement with bound parameters. Used only by the hub thread.
//
// Message ids come from SQLite's AUTOINCREMENT rowid: strictly increasing and
// never reused, which is what gives every client the same message order.

#define SDB_TOKEN_HASH_BYTES 32u
#define SDB_PASSWORD_HASH_CHARS 128u  // Including the NUL (= AUTH_PASSWORD_HASH_CHARS).
#define SDB_SECRET_HASH_BYTES 32u

typedef struct ServerDb ServerDb;

typedef struct {
    uint64_t id;
    StrSlice name;
    const uint8_t *token_hash;  // SDB_TOKEN_HASH_BYTES
    // Part 5. Text is NOT validated here: the hub checks it like wire input.
    bool has_password;
    StrSlice display_name;
    StrSlice status;
    StrSlice bio;
    uint64_t profile_rev;
    AvatarPair avatar;  // has_avatar false when the columns are absent or malformed.
    // Part 9: published signed E2EE identity bundle.
    bool has_e2ee_key;
    E2eePublicBundle e2ee_key;
    // Part 15: profile extras in wire form (NOT validated here; may be empty)
    // and whether the account was deleted.
    ByteSlice profile_extras;
    bool is_deactivated;
    uint8_t guest_kind;  // Part 16: ProtoGuestKind (NOT validated here).
    uint64_t remote_global_id;  // Part 16: non-zero for a federated person.
} SdbUser;

typedef struct {
    uint64_t id;
    StrSlice name;
    // Direct messages only: the two users, lower id first. {0, 0} for a
    // named channel. NOT validated here (the hub checks them on load).
    uint64_t dm_user_ids[2];
    uint64_t creator_id;  // 0: created by the server (#general). Part 10: may remove members.
    // Part 16. NOT validated here (the hub checks them on load).
    uint8_t kind;         // 0 named, 1 DM, 2 group DM.
    uint8_t visibility;   // 0 public, 1 private.
    StrSlice topic;
    StrSlice description;
    bool is_archived;
    bool is_deleted;
    uint32_t member_epoch;
    int64_t created_at_ms;
} SdbChannel;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    StrSlice body;  // May be empty when has_attachment.
    bool has_attachment;
    Attachment attachment;  // Re-validated when read.
} SdbMessage;

// Slices are only valid during the callback. Rows arrive in ascending id order.
typedef void (*SdbUserVisitor)(const SdbUser *user, void *userdata);
typedef void (*SdbChannelVisitor)(const SdbChannel *channel, void *userdata);
typedef void (*SdbMemberVisitor)(uint64_t channel_id, uint64_t user_id, void *userdata);
// Return false to stop early.
typedef bool (*SdbMessageVisitor)(const SdbMessage *msg, void *userdata);

ErrCode sdb_open(const char *path, ServerDb **out_db);
void sdb_close(ServerDb **db);

ErrCode sdb_load_users(ServerDb *db, SdbUserVisitor visit, void *userdata);
ErrCode sdb_load_channels(ServerDb *db, SdbChannelVisitor visit, void *userdata);
ErrCode sdb_load_members(ServerDb *db, SdbMemberVisitor visit, void *userdata);

// password_hash: an Argon2id string, or NULL (only for tests of old accounts).
ErrCode sdb_insert_user(ServerDb *db, StrSlice name, const uint8_t token_hash[SDB_TOKEN_HASH_BYTES],
                        const char *password_hash, int64_t now_ms, uint64_t *out_id);
// creator_id 0 = created by the server (e.g. #general). visibility: 0
// public, 1 private (Part 16).
ErrCode sdb_insert_channel(ServerDb *db, StrSlice name, uint64_t creator_id, uint8_t visibility, int64_t now_ms,
                           uint64_t *out_id);
ErrCode sdb_insert_member(ServerDb *db, uint64_t channel_id, uint64_t user_id, int64_t now_ms);
// The DM between users lo <= hi (equal: notes to self), with its members.
// ERR_DB when that pair already has one (unique index).
ErrCode sdb_insert_dm_channel(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, int64_t now_ms,
                              uint64_t *out_id);

// --- Blobs (Part 3) ---
// Records that the store holds `sha256` and that `owner_id` uploaded it
// (proof of possession). Idempotent.
ErrCode sdb_record_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                        uint64_t owner_id, int64_t now_ms);
// Whether user_id uploaded the blob, and its size if so.
ErrCode sdb_blob_owned(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                       bool *out_owned, uint64_t *out_size);
// Whether user_id may download the blob: an owner, or a member of a channel
// where it was posted.
ErrCode sdb_blob_visible(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                         bool *out_visible);

// Messages of one channel with id > after_id, oldest first, at most `limit`.
ErrCode sdb_visit_messages_after(ServerDb *db, uint64_t channel_id, uint64_t after_id,
                                 uint32_t limit, SdbMessageVisitor visit, void *userdata);

// --- Emotes and reactions (Part 4) ---

typedef struct {
    uint64_t id;
    StrSlice name;
    const uint8_t *sha256;  // ATTACH_SHA256_BYTES
    uint64_t size;
    uint64_t creator_id;
} SdbEmote;

typedef struct {
    uint64_t seq;
    uint64_t message_id;
    uint64_t user_id;
    StrSlice name;
    bool is_active;
} SdbReaction;

typedef void (*SdbEmoteVisitor)(const SdbEmote *emote, void *userdata);
// Return false to stop early. Rows arrive in ascending seq order.
typedef bool (*SdbReactionVisitor)(const SdbReaction *reaction, void *userdata);

ErrCode sdb_load_emotes(ServerDb *db, SdbEmoteVisitor visit, void *userdata);
// ERR_ALREADY_EXISTS when the name is taken.
ErrCode sdb_insert_emote(ServerDb *db, StrSlice name, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                         uint64_t creator_id, int64_t now_ms, uint64_t *out_id);

// Whether user_id currently reacts to the message with `name`.
ErrCode sdb_reaction_is_active(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,
                               bool *out_active);
// Distinct reaction names active on a message, and whether `name` is one.
ErrCode sdb_reaction_names(ServerDb *db, uint64_t message_id, StrSlice name, uint32_t *out_distinct,
                           bool *out_has_name);
// Stores a reaction change (insert or update) with its sequence number.
ErrCode sdb_set_reaction(ServerDb *db, uint64_t message_id, uint64_t user_id, StrSlice name,
                         uint64_t channel_id, bool is_active, uint64_t seq);
ErrCode sdb_max_reaction_seq(ServerDb *db, uint64_t *out_seq);
// Reaction changes in a channel with seq > after_seq, oldest first.
ErrCode sdb_visit_reactions_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                  SdbReactionVisitor visit, void *userdata);

// --- Accounts, sessions and profiles (Part 5, server_db_account.c) ---

// Small hub-wide secrets and settings (identity key, token key).
// *out_found false when the key is absent; ERR_BUFFER_TOO_SMALL when the
// stored value is not exactly `len` bytes long.
ErrCode sdb_meta_get(ServerDb *db, const char *key, uint8_t *out, size_t len, bool *out_found);
ErrCode sdb_meta_set(ServerDb *db, const char *key, ByteSlice value);

// *out_has false for an account without a password (pre-v5).
ErrCode sdb_password_hash(ServerDb *db, uint64_t user_id, char out_hash[SDB_PASSWORD_HASH_CHARS], bool *out_has);
ErrCode sdb_set_password_hash(ServerDb *db, uint64_t user_id, const char *password_hash);
ErrCode sdb_set_profile(ServerDb *db, uint64_t user_id, StrSlice display_name, StrSlice status, StrSlice bio,
                        uint64_t revision);
ErrCode sdb_set_avatar(ServerDb *db, uint64_t user_id, const AvatarPair *avatar, uint64_t revision);

typedef struct {
    uint64_t user_id;
    uint8_t secret_hash[SDB_SECRET_HASH_BYTES];
    int64_t expires_at_ms;
} SdbSession;

ErrCode sdb_insert_session(ServerDb *db, uint64_t user_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms, uint64_t *out_session_id);
ErrCode sdb_find_session(ServerDb *db, uint64_t session_id, bool *out_found, SdbSession *out_session);
ErrCode sdb_delete_session(ServerDb *db, uint64_t session_id);
// Deletes expired sessions, then all but the user's newest `keep` (if user_id != 0).
ErrCode sdb_prune_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t keep);
// Token refresh: the session gets a new secret and expiry (the old token dies).
ErrCode sdb_refresh_session(ServerDb *db, uint64_t session_id, const uint8_t secret_hash[SDB_SECRET_HASH_BYTES],
                            int64_t expires_at_ms);
// Revokes every session of the user (after a password reset).
ErrCode sdb_delete_user_sessions(ServerDb *db, uint64_t user_id);

// *out_found false when no account has this name.
ErrCode sdb_find_user_id(ServerDb *db, StrSlice name, bool *out_found, uint64_t *out_user_id);

// Password reset codes: one per user; setting replaces the previous one.
ErrCode sdb_set_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                           int64_t now_ms, int64_t expires_at_ms);
// Spends the user's code if `code_hash` matches it and it has not expired:
// *out_matches true and the row is deleted. An expired row is deleted
// without matching. A wrong code leaves the row (the hub's lockout bounds
// the guesses).
ErrCode sdb_take_reset_code(ServerDb *db, uint64_t user_id, const uint8_t code_hash[SDB_SECRET_HASH_BYTES],
                            int64_t now_ms, bool *out_matches);

// Whether a message, emote or avatar still uses the blob.
ErrCode sdb_blob_is_referenced(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], bool *out_referenced);
// Forgets the blob and its owners (the caller removes the file).
ErrCode sdb_delete_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES]);

// --- Segment log support (Part 8) ---
// Records that a blob was posted in a channel (for download visibility & GC
// without storing message rows in SQLite). Idempotent.
ErrCode sdb_record_channel_blob(ServerDb *db, uint64_t channel_id,
                                const uint8_t sha256[ATTACH_SHA256_BYTES]);
// Highest legacy message id in SQLite (0 when empty).
ErrCode sdb_max_message_id(ServerDb *db, uint64_t *out_id);
typedef void (*SdbUserBytesVisitor)(uint64_t user_id, uint64_t total_bytes, void *userdata);
// Sums owned blob bytes per user for per-user storage quota initialization.
ErrCode sdb_load_user_blob_bytes(ServerDb *db, SdbUserBytesVisitor visit, void *userdata);

// --- E2EE Key Directory (Part 9) ---
ErrCode sdb_set_user_e2ee_key(ServerDb *db, uint64_t user_id, const E2eePublicBundle *bundle);

// --- Membership removal & Sender Key mailbox (Part 10, server_db_e2ee.c) ---
#define SDB_MAX_SENDER_KEY_BYTES 512u  // Matches PROTO_MAX_SENDER_KEY_BYTES.

typedef struct {
    uint64_t row_id;  // Bootstrap cursor: strictly increasing per recipient.
    uint64_t channel_id;
    uint64_t sender_id;
    uint32_t epoch;
    uint8_t ciphertext[SDB_MAX_SENDER_KEY_BYTES];
    size_t ciphertext_len;
} SdbSenderKey;

// Removes the membership row and every Sender Key the user sent or received
// in that channel, atomically.
ErrCode sdb_remove_member(ServerDb *db, uint64_t channel_id, uint64_t user_id);
// Stores one opaque Sender Key for a recipient, keeping only the newest
// `keep_epochs` per (channel, sender, recipient).
ErrCode sdb_put_sender_key(ServerDb *db, uint64_t channel_id, uint64_t sender_id, uint64_t recipient_id,
                           uint32_t epoch, ByteSlice ciphertext, int64_t now_ms, uint32_t keep_epochs);
// The recipient's next stored Sender Key after `after_row_id` (*out_found false at the end).
ErrCode sdb_next_sender_key(ServerDb *db, uint64_t recipient_id, uint64_t after_row_id, bool *out_found,
                            SdbSenderKey *out_key);

// --- Part 12 (protocol v11): zero-knowledge message metadata ----------------
// Tracks ONLY numeric IDs, timestamps, counts, and flags — never plaintext.
typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    uint8_t msg_kind;              // ProtoMsgKind: 0=POST, 1=EDIT, 2=DELETE
    uint64_t parent_id;            // 0 = top-level; non-zero = thread reply
    uint64_t target_message_id;    // non-zero for EDIT/DELETE
    bool broadcast_to_channel;
    uint32_t reply_count;
    int64_t last_reply_at_ms;
    int64_t edited_at_ms;
    bool deleted;
} SdbMessageMeta;

ErrCode sdb_record_message_meta(ServerDb *db, const SdbMessageMeta *meta);
ErrCode sdb_get_message_meta(ServerDb *db, uint64_t message_id, bool *out_found,
                             SdbMessageMeta *out_meta);
ErrCode sdb_bump_thread_reply(ServerDb *db, uint64_t parent_id, int64_t reply_at_ms);
ErrCode sdb_mark_message_edited(ServerDb *db, uint64_t target_message_id, int64_t edited_at_ms);
// Marks target_message_id deleted (and decrements parent's reply_count if it was a reply).
ErrCode sdb_mark_message_deleted(ServerDb *db, uint64_t target_message_id);
// True if `message_id` is a deleted POST or an EDIT targeting a deleted POST,
// so the hub stops serving old ciphertext on sync.
ErrCode sdb_record_is_redacted(ServerDb *db, uint64_t message_id, bool *out_redacted);

// --- Part 13 (protocol v12): workspace invites (server_db_invite.c) ---------
#define SDB_INVITE_HASH_BYTES 32u

typedef struct {
    uint64_t id;
    uint8_t code_hash[SDB_INVITE_HASH_BYTES];
    uint64_t creator_id;   // 0 = operator (CLI).
    int64_t created_at_ms;
    int64_t expires_at_ms; // 0 = never.
    uint32_t max_uses;     // 0 = unlimited.
    uint32_t uses_count;
    bool is_revoked;
} SdbInvite;

// Return false to stop early. Rows arrive in ascending id order.
typedef bool (*SdbInviteVisitor)(const SdbInvite *invite, void *userdata);

// Usable = not revoked, not expired at now_ms, and not used up.
bool sdb_invite_is_usable(const SdbInvite *invite, int64_t now_ms);
ErrCode sdb_insert_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t creator_id,
                          int64_t now_ms, int64_t expires_at_ms, uint32_t max_uses, uint64_t *out_id);
// *out_found false when no invite has this hash. The stored hash is compared
// in constant time before a row counts as found.
ErrCode sdb_find_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found,
                        SdbInvite *out_invite);
// Spends one use if (and only if) the invite is usable at now_ms, in a single
// atomic statement; records who redeemed it. *out_redeemed false otherwise.
ErrCode sdb_redeem_invite(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint64_t user_id,
                          int64_t now_ms, bool *out_redeemed);
// creator_id 0: any invite (operator). Otherwise only that creator's.
ErrCode sdb_revoke_invite(ServerDb *db, uint64_t invite_id, uint64_t creator_id, bool *out_found);
ErrCode sdb_revoke_invite_by_hash(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], bool *out_found);
// creator_id 0: every invite. At most `limit` rows with id > after_id.
ErrCode sdb_visit_invites(ServerDb *db, uint64_t creator_id, uint64_t after_id, uint32_t limit,
                          SdbInviteVisitor visit, void *userdata);
// Stored blobs and their total size (/metrics).
ErrCode sdb_blob_totals(ServerDb *db, uint64_t *out_files, uint64_t *out_bytes);
// Health check (/healthz): the database answers a trivial query.
ErrCode sdb_ping(ServerDb *db);
// Groups several writes atomically (only compile-time constant SQL inside).
ErrCode sdb_begin(ServerDb *db);
ErrCode sdb_commit(ServerDb *db);
void sdb_rollback(ServerDb *db);
// The underlying file path is needed by --backup; NULL for ":memory:".
// Online snapshot of the whole database into dest_path (SQLite backup API).
ErrCode sdb_backup_to(ServerDb *db, const char *dest_path);
// PRAGMA integrity_check on a database file, opened read-only.
ErrCode sdb_check_integrity(const char *path);

// --- Part 14A (protocol v13): pins & read cursors (server_db_pins.c) -------

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t pinned_by;
    int64_t pinned_at_ms;
} SdbPin;

typedef struct {
    uint64_t channel_id;
    uint64_t user_id;
    uint64_t last_read_id;  // 0 = nothing read.
    int64_t read_at_ms;
    bool is_shared;         // Opted in to read receipts for this cursor.
} SdbReadCursor;

ErrCode sdb_count_pins(ServerDb *db, uint64_t channel_id, uint32_t *out_count);
// *out_added is false when the message was already pinned.
ErrCode sdb_add_pin(ServerDb *db, const SdbPin *pin, bool *out_added);
// *out_removed is false when the message was not pinned.
ErrCode sdb_remove_pin(ServerDb *db, uint64_t channel_id, uint64_t message_id, bool *out_removed);
// Up to `cap` pins of a channel with message_id > after_message_id, ascending.
ErrCode sdb_list_pins(ServerDb *db, uint64_t channel_id, uint64_t after_message_id, SdbPin *out,
                      uint32_t cap, uint32_t *out_count);
ErrCode sdb_set_read_cursor(ServerDb *db, const SdbReadCursor *cursor);
// Cursors of a channel visible to `viewer_id` (their own, plus shared ones)
// with user_id > after_user_id, ascending by user id.
ErrCode sdb_list_read_cursors(ServerDb *db, uint64_t channel_id, uint64_t viewer_id, uint64_t after_user_id,
                              SdbReadCursor *out, uint32_t cap, uint32_t *out_count);
// A member left or was removed: their cursor goes with them.
ErrCode sdb_delete_member_cursor(ServerDb *db, uint64_t channel_id, uint64_t user_id);

// --- Part 14B (protocol v13): scheduled E2EE messages & personal bookmarks ---
#define SDB_MAX_E2EE_BYTES          16384u  // Matches PROTO_MAX_E2EE_BYTES.
#define SDB_MAX_BOOKMARK_BLOB_BYTES 32000u  // Matches PROTO_MAX_BOOKMARK_BLOB_BYTES.

typedef struct {
    uint64_t id;
    uint64_t user_id;
    uint64_t channel_id;
    int64_t deliver_at_ms;
    int64_t created_at_ms;
    uint64_t parent_id;
    bool broadcast_to_channel;
    bool has_blob;
    uint8_t blob_sha256[ATTACH_SHA256_BYTES];
    uint64_t blob_size;
    size_t ciphertext_len;
} SdbScheduledMeta;

ErrCode sdb_count_user_scheduled(ServerDb *db, uint64_t user_id, uint32_t *out_count);
ErrCode sdb_insert_scheduled(ServerDb *db, const SdbScheduledMeta *meta, ByteSlice ciphertext,
                             uint64_t *out_id);
ErrCode sdb_delete_scheduled_own(ServerDb *db, uint64_t scheduled_id, uint64_t user_id, bool *out_deleted);
ErrCode sdb_delete_scheduled_by_id(ServerDb *db, uint64_t scheduled_id);
ErrCode sdb_list_user_scheduled(ServerDb *db, uint64_t user_id, SdbScheduledMeta *out, uint32_t cap,
                                uint32_t *out_count);
// Returns 0 in *out_due_ms when there are no pending scheduled messages.
ErrCode sdb_next_scheduled_due_ms(ServerDb *db, int64_t *out_due_ms);
// Fetches the earliest scheduled message with deliver_at_ms <= now_ms.
ErrCode sdb_next_due_scheduled(ServerDb *db, int64_t now_ms, SdbScheduledMeta *out_meta, uint8_t *out_ct,
                               size_t ct_cap, bool *out_found);
ErrCode sdb_get_user_bookmarks(ServerDb *db, uint64_t user_id, uint64_t *out_version,
                               int64_t *out_updated_at_ms, uint8_t *out_blob, size_t blob_cap,
                               size_t *out_len, bool *out_found);
ErrCode sdb_set_user_bookmarks(ServerDb *db, uint64_t user_id, uint64_t version, int64_t updated_at_ms,
                               ByteSlice blob);

// --- Part 15 (protocol v14): accounts, groups, 2FA, key backups (server_db_v14.c) ---
#define SDB_TOTP_SECRET_BYTES     20u
#define SDB_MAX_GROUP_MEMBER_IDS  256u
#define SDB_MAX_KEY_BACKUP_BYTES  1024u

// Empty `extras` clears the column (the default extras).
ErrCode sdb_set_profile_extras(ServerDb *db, uint64_t user_id, ByteSlice extras, uint64_t revision);
// Deletes the account: password, profile, keys, sessions, memberships,
// cursors, scheduled messages, bookmarks, Sender Keys, 2FA and backup, in one
// transaction. The row (id and name) stays: names are never reused.
ErrCode sdb_deactivate_user(ServerDb *db, uint64_t user_id, const uint8_t new_token_hash[SDB_TOKEN_HASH_BYTES],
                            uint64_t revision, int64_t now_ms);

typedef struct {
    uint64_t id;
    StrSlice name;          // NOT validated here.
    uint64_t creator_id;
    ByteSlice member_ids;   // Big-endian u64s; NOT validated here.
} SdbUserGroup;
typedef void (*SdbUserGroupVisitor)(const SdbUserGroup *group, void *userdata);

ErrCode sdb_load_user_groups(ServerDb *db, SdbUserGroupVisitor visit, void *userdata);
// ERR_ALREADY_EXISTS when the name is taken.
ErrCode sdb_insert_user_group(ServerDb *db, StrSlice name, uint64_t creator_id, int64_t now_ms,
                              ByteSlice member_ids, uint64_t *out_id);
ErrCode sdb_update_user_group(ServerDb *db, uint64_t group_id, StrSlice name, ByteSlice member_ids);
ErrCode sdb_delete_user_group(ServerDb *db, uint64_t group_id);

typedef struct {
    uint8_t secret[SDB_TOTP_SECRET_BYTES];  // SECRET.
    bool is_enabled;
    uint64_t last_step;      // Highest step accepted so far (replay guard).
    uint32_t fail_count;     // Wrong codes in the current window.
    int64_t fail_window_ms;  // Wall clock start of that window (0 = none).
} SdbTotp;

ErrCode sdb_get_totp(ServerDb *db, uint64_t user_id, bool *out_found, SdbTotp *out_totp);
// Stores a new pending (not yet enabled) secret; never replaces an enabled one.
ErrCode sdb_set_totp_pending(ServerDb *db, uint64_t user_id, const uint8_t secret[SDB_TOTP_SECRET_BYTES]);
ErrCode sdb_update_totp_state(ServerDb *db, uint64_t user_id, const SdbTotp *state);
// Removes the secret and every recovery code.
ErrCode sdb_delete_totp(ServerDb *db, uint64_t user_id);
// Replaces every recovery code of the user with these hashes.
ErrCode sdb_set_recovery_codes(ServerDb *db, uint64_t user_id, const uint8_t (*hashes)[SDB_SECRET_HASH_BYTES],
                               uint32_t count);
// Spends a recovery code: *out_matched true when it existed (now deleted).
ErrCode sdb_take_recovery_code(ServerDb *db, uint64_t user_id, const uint8_t hash[SDB_SECRET_HASH_BYTES],
                               bool *out_matched);

ErrCode sdb_get_key_backup(ServerDb *db, uint64_t user_id, bool *out_found, int64_t *out_updated_at_ms,
                           uint8_t *out_blob, size_t blob_cap, size_t *out_len);
ErrCode sdb_set_key_backup(ServerDb *db, uint64_t user_id, int64_t updated_at_ms, ByteSlice blob);
ErrCode sdb_delete_key_backup(ServerDb *db, uint64_t user_id);

// --- Part 16 (protocol v15): channels, documents, sidebar, guests (server_db_v15.c) ---
#define SDB_MAX_DOC_OP_BYTES        16384u  // Matches PROTO_MAX_DOC_OP_BYTES.
#define SDB_MAX_SIDEBAR_BLOB_BYTES  16000u  // Matches PROTO_MAX_SIDEBAR_BLOB_BYTES.
#define SDB_MAX_GUEST_CHANNELS      16u     // Matches PROTO_MAX_GUEST_CHANNELS.

// A group DM keyed by `key_name` (unique; derived from its member set) and
// its members (the creator included), in one transaction.
ErrCode sdb_insert_group_dm(ServerDb *db, StrSlice key_name, uint64_t creator_id, int64_t now_ms,
                            const uint64_t *member_ids, size_t count, uint64_t *out_id);
ErrCode sdb_set_channel_name(ServerDb *db, uint64_t channel_id, StrSlice name);
ErrCode sdb_set_channel_topic(ServerDb *db, uint64_t channel_id, StrSlice topic);
ErrCode sdb_set_channel_description(ServerDb *db, uint64_t channel_id, StrSlice description);
ErrCode sdb_set_channel_visibility(ServerDb *db, uint64_t channel_id, uint8_t visibility);
// archived_at_ms 0: unarchive.
ErrCode sdb_set_channel_archived(ServerDb *db, uint64_t channel_id, int64_t archived_at_ms);
// Group DM -> private named channel created by creator_id.
ErrCode sdb_convert_group_dm(ServerDb *db, uint64_t channel_id, StrSlice name, uint64_t creator_id);
// Marks the channel deleted (its name is freed) and removes its members,
// pins, read cursors, Sender Keys and documents, in one transaction.
ErrCode sdb_delete_channel(ServerDb *db, uint64_t channel_id, int64_t now_ms);
ErrCode sdb_bump_member_epoch(ServerDb *db, uint64_t channel_id);

typedef struct {
    uint64_t channel_id;
    uint64_t seq;
    uint64_t doc_id;
    uint8_t doc_kind;       // NOT validated when read.
    uint64_t author_id;
    uint64_t recipient_id;
    uint32_t key_id;
    uint64_t client_nonce;
    int64_t sent_at_ms;
    uint32_t member_epoch;
    ByteSlice ciphertext;   // Valid only during a visit.
} SdbDocOp;

// Return false to stop early. Rows arrive in ascending seq order.
typedef bool (*SdbDocOpVisitor)(const SdbDocOp *op, void *userdata);
typedef void (*SdbChannelDocsVisitor)(uint64_t channel_id, uint32_t doc_count, uint64_t max_seq, void *userdata);

// *out_found false when the channel has no document `doc_id` yet.
ErrCode sdb_doc_info(ServerDb *db, uint64_t channel_id, uint64_t doc_id, bool *out_found, uint8_t *out_kind,
                     uint32_t *out_op_count);
// Stores one op (creating its document row first when is_new_doc), and
// counts it against the document, in one transaction.
ErrCode sdb_append_doc_op(ServerDb *db, const SdbDocOp *op, bool is_new_doc);
ErrCode sdb_visit_doc_ops_after(ServerDb *db, uint64_t channel_id, uint64_t after_seq, uint32_t limit,
                                SdbDocOpVisitor visit, void *userdata);
// Per channel with documents: how many, and the highest op seq (startup).
ErrCode sdb_load_channel_docs(ServerDb *db, SdbChannelDocsVisitor visit, void *userdata);

ErrCode sdb_get_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t *out_version, int64_t *out_updated_at_ms,
                             uint8_t *out_blob, size_t blob_cap, size_t *out_len, bool *out_found);
ErrCode sdb_set_user_sidebar(ServerDb *db, uint64_t user_id, uint64_t version, int64_t updated_at_ms,
                             ByteSlice blob);

ErrCode sdb_set_user_guest(ServerDb *db, uint64_t user_id, uint8_t guest_kind);
// Part 16: a federated person's local row ("name@label"); token_hash is
// random and no password is ever set.
ErrCode sdb_insert_remote_user(ServerDb *db, StrSlice name, uint64_t global_id,
                               const uint8_t token_hash[SDB_TOKEN_HASH_BYTES], int64_t now_ms, uint64_t *out_id);
// channel_ids: big-endian u64s (at most SDB_MAX_GUEST_CHANNELS).
ErrCode sdb_set_invite_guest(ServerDb *db, uint64_t invite_id, uint8_t guest_kind, ByteSlice channel_ids);
// The guest grant of the invite with this hash (kind 0 and no ids for a
// member invite). Ids are NOT validated here.
ErrCode sdb_invite_guest(ServerDb *db, const uint8_t code_hash[SDB_INVITE_HASH_BYTES], uint8_t *out_kind,
                         uint64_t *out_ids, size_t cap, size_t *out_count);

// --- Part 21 (protocol v19): administration, moderation, retention (server_db_v16.c) ---
#define SDB_AUDIT_HASH_BYTES        32u
#define SDB_MAX_AUDIT_DETAIL_BYTES  200u    // Matches PROTO_MAX_AUDIT_DETAIL_BYTES.
#define SDB_MAX_REPORT_NOTE_BYTES   250u    // Matches PROTO_MAX_REPORT_NOTE_BYTES.
#define SDB_MAX_REPORT_SEALED_BYTES 16384u  // Matches PROTO_MAX_REPORT_SEALED_BYTES.
#define SDB_MAX_SSO_SUBJECT_BYTES   255u

typedef struct {
    uint64_t user_id;
    uint8_t role;            // NOT validated when read.
    bool is_banned;
    uint64_t quota_bytes;    // 0 = the hub default.
    StrSlice sso_subject;    // Empty when the account has none. Valid during a visit.
    int64_t created_at_ms;
} SdbUserAdmin;

typedef void (*SdbUserAdminVisitor)(const SdbUserAdmin *row, void *userdata);
ErrCode sdb_load_user_admin(ServerDb *db, SdbUserAdminVisitor visit, void *userdata);
ErrCode sdb_set_user_role(ServerDb *db, uint64_t user_id, uint8_t role);
// The stored role, read fresh for every admin request; *out_is_disabled when
// the account is banned or deleted.
ErrCode sdb_get_user_role(ServerDb *db, uint64_t user_id, bool *out_found, uint8_t *out_role, bool *out_is_disabled);
// banned_at_ms 0 lifts the ban.
ErrCode sdb_set_user_banned(ServerDb *db, uint64_t user_id, int64_t banned_at_ms);
ErrCode sdb_set_user_quota(ServerDb *db, uint64_t user_id, uint64_t quota_bytes);
ErrCode sdb_set_user_sso_subject(ServerDb *db, uint64_t user_id, StrSlice subject);
ErrCode sdb_find_user_by_sso_subject(ServerDb *db, StrSlice subject, bool *out_found, uint64_t *out_user_id);
ErrCode sdb_count_user_sessions(ServerDb *db, uint64_t user_id, int64_t now_ms, uint32_t *out_count);

typedef void (*SdbIdPairVisitor)(uint64_t a, uint64_t b, void *userdata);
// (channel_id, posting_policy) for every channel whose policy is not 0.
ErrCode sdb_load_channel_policies(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_channel_posting(ServerDb *db, uint64_t channel_id, uint8_t policy);
// (channel_id, user_id), ascending.
ErrCode sdb_load_channel_managers(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_channel_manager(ServerDb *db, uint64_t channel_id, uint64_t user_id, bool is_manager);

ErrCode sdb_delete_emote(ServerDb *db, uint64_t emote_id);
ErrCode sdb_rename_emote(ServerDb *db, uint64_t emote_id, StrSlice name);

typedef struct {
    uint64_t id;
    int64_t at_ms;
    uint64_t actor_id;
    uint16_t action;
    uint8_t target_kind;
    uint64_t target_id;
    StrSlice detail;  // Valid during a visit.
    uint8_t prev_hash[SDB_AUDIT_HASH_BYTES];
    uint8_t hash[SDB_AUDIT_HASH_BYTES];
} SdbAuditRow;

// Return false to stop early.
typedef bool (*SdbAuditVisitor)(const SdbAuditRow *row, void *userdata);
// The newest row's id and hash (*out_found false on an empty log).
ErrCode sdb_audit_last(ServerDb *db, bool *out_found, uint64_t *out_id, uint8_t out_hash[SDB_AUDIT_HASH_BYTES]);
// Inserts with the explicit id row->id (the chain covers it).
ErrCode sdb_audit_insert(ServerDb *db, const SdbAuditRow *row);
// Ascending ids after after_id.
ErrCode sdb_audit_visit_after(ServerDb *db, uint64_t after_id, uint32_t limit, SdbAuditVisitor visit,
                              void *userdata);
// Descending ids before before_id (0 = from the newest).
ErrCode sdb_audit_visit_before(ServerDb *db, uint64_t before_id, uint32_t limit, SdbAuditVisitor visit,
                               void *userdata);

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t reporter_id;
    uint64_t author_id;
    uint8_t reason;   // NOT validated when read.
    uint8_t status;
    uint8_t action;
    int64_t created_at_ms;
    StrSlice note;    // Valid during a visit only (empty in sdb_report_brief).
    ByteSlice sealed;
} SdbReport;

typedef bool (*SdbReportVisitor)(const SdbReport *row, void *userdata);
// ERR_ALREADY_EXISTS when this reporter already reported this message.
ErrCode sdb_insert_report(ServerDb *db, const SdbReport *report, int64_t now_ms, uint64_t *out_id);
// Numeric fields only.
ErrCode sdb_report_brief(ServerDb *db, uint64_t report_id, bool *out_found, SdbReport *out);
ErrCode sdb_visit_reports(ServerDb *db, bool include_resolved, uint64_t after_id, uint32_t limit,
                          SdbReportVisitor visit, void *userdata);
ErrCode sdb_resolve_report(ServerDb *db, uint64_t report_id, uint8_t action, uint64_t by_user_id, int64_t now_ms);
ErrCode sdb_count_open_reports(ServerDb *db, uint32_t *out_count);

// (channel_id, days); channel 0 = the workspace default.
ErrCode sdb_load_retention(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
// Stores the rule; clear removes it.
ErrCode sdb_set_retention(ServerDb *db, uint64_t channel_id, uint32_t days, bool clear);

typedef struct {
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
} SdbBlobRef;

// Every blob recorded as attached in the channel (up to cap).
ErrCode sdb_channel_blob_shas(ServerDb *db, uint64_t channel_id, SdbBlobRef *out, size_t cap, size_t *out_count);
ErrCode sdb_delete_channel_blob(ServerDb *db, uint64_t channel_id, const uint8_t sha256[ATTACH_SHA256_BYTES]);
// Blobs created before the cutoff that nothing references any more: no
// channel attachment, emote, avatar or scheduled message (up to cap).
ErrCode sdb_orphan_blobs(ServerDb *db, int64_t created_before_ms, SdbBlobRef *out, size_t cap, size_t *out_count);
// The users who uploaded a blob (up to cap).
ErrCode sdb_blob_owner_ids(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t *out, size_t cap,
                           size_t *out_count);

// (group_a, group_b) with group_a < group_b.
ErrCode sdb_load_barriers(ServerDb *db, SdbIdPairVisitor visit, void *userdata);
ErrCode sdb_set_barrier(ServerDb *db, uint64_t group_a, uint64_t group_b, bool is_set, int64_t now_ms);

// Moderation: marks any message (plaintext or E2EE) deleted, creating its
// metadata row when it has none. SYNC never serves it again.
ErrCode sdb_redact_message(ServerDb *db, uint64_t channel_id, uint64_t message_id, uint64_t author_id);

#endif
