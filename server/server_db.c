#include "server_db.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "platform/plat_fs.h"
#include "server_db_internal.h"

// Bump SDB_SCHEMA_VERSION and add a migration step when the schema changes;
// never edit an already-shipped step.
#define SDB_SCHEMA_VERSION 16

static const char *const SDB_SCHEMA_V1 =
    "CREATE TABLE users ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  name          TEXT    NOT NULL UNIQUE,"
    "  token_hash    BLOB    NOT NULL CHECK (length(token_hash) = 32),"
    "  created_at_ms INTEGER NOT NULL"
    ");"
    "CREATE TABLE channels ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  name          TEXT    NOT NULL UNIQUE,"
    "  created_by    INTEGER REFERENCES users(id),"
    "  created_at_ms INTEGER NOT NULL"
    ");"
    "CREATE TABLE channel_members ("
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  user_id       INTEGER NOT NULL REFERENCES users(id),"
    "  joined_at_ms  INTEGER NOT NULL,"
    "  PRIMARY KEY (channel_id, user_id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE messages ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  author_id     INTEGER NOT NULL REFERENCES users(id),"
    "  body          TEXT    NOT NULL,"
    "  sent_at_ms    INTEGER NOT NULL"
    ");"
    "CREATE INDEX messages_by_channel ON messages(channel_id, id);"
    "PRAGMA user_version = 1;";

// Part 3: attachments. A message may reference one blob; `blobs` lists what
// the blob store holds and `blob_owners` who has proven possession of each
// one by uploading it (only owners may post a blob to a channel).
static const char *const SDB_SCHEMA_V2 =
    "ALTER TABLE messages ADD COLUMN att_sha BLOB;"
    "ALTER TABLE messages ADD COLUMN att_size INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_kind INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_width INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_height INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_duration_ms INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_name TEXT;"
    "CREATE INDEX messages_by_blob ON messages(att_sha) WHERE att_sha IS NOT NULL;"
    "CREATE TABLE blobs ("
    "  sha           BLOB    PRIMARY KEY CHECK (length(sha) = 32),"
    "  size          INTEGER NOT NULL,"
    "  created_at_ms INTEGER NOT NULL"
    ") WITHOUT ROWID;"
    "CREATE TABLE blob_owners ("
    "  sha           BLOB    NOT NULL REFERENCES blobs(sha),"
    "  user_id       INTEGER NOT NULL REFERENCES users(id),"
    "  PRIMARY KEY (sha, user_id)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 2;";

// Part 4: custom emotes and reactions. A reaction row is the latest state of
// one (message, user, name) triple; `seq` is a hub-wide counter bumped on
// every change, which lets a client catch up with "changes after seq N".
// Rows are never deleted (is_active = 0), so removals sync the same way.
static const char *const SDB_SCHEMA_V3 =
    "CREATE TABLE emotes ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  name          TEXT    NOT NULL UNIQUE,"
    "  sha           BLOB    NOT NULL REFERENCES blobs(sha),"
    "  size          INTEGER NOT NULL,"
    "  creator_id    INTEGER NOT NULL REFERENCES users(id),"
    "  created_at_ms INTEGER NOT NULL"
    ");"
    "CREATE INDEX emotes_by_sha ON emotes(sha);"
    "CREATE TABLE reactions ("
    "  message_id    INTEGER NOT NULL REFERENCES messages(id),"
    "  user_id       INTEGER NOT NULL REFERENCES users(id),"
    "  name          TEXT    NOT NULL,"
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  is_active     INTEGER NOT NULL,"
    "  seq           INTEGER NOT NULL UNIQUE,"
    "  PRIMARY KEY (message_id, user_id, name)"
    ") WITHOUT ROWID;"
    "CREATE INDEX reactions_by_channel_seq ON reactions(channel_id, seq);"
    "PRAGMA user_version = 3;";

// Part 5: accounts and profiles.
//   * users.password_hash: Argon2id string; NULL for accounts created before
//     passwords existed (claimed with their old token, see hub_auth.c).
//     users.token_hash stays for those claims; new accounts get a random,
//     unusable value there.
//   * Profile text and the two avatar renditions, with a revision counter
//     bumped on every change (clients ignore stale updates).
//   * sessions: one row per signed-in device. The token's secret is stored
//     hashed; deleting the row revokes the token.
//   * hub_meta: the hub's identity key pair and token-signing key.
static const char *const SDB_SCHEMA_V4 =
    "ALTER TABLE users ADD COLUMN password_hash TEXT;"
    "ALTER TABLE users ADD COLUMN display_name TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE users ADD COLUMN status TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE users ADD COLUMN bio TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE users ADD COLUMN profile_rev INTEGER NOT NULL DEFAULT 1;"
    "ALTER TABLE users ADD COLUMN avatar_small_sha BLOB REFERENCES blobs(sha);"
    "ALTER TABLE users ADD COLUMN avatar_small_size INTEGER;"
    "ALTER TABLE users ADD COLUMN avatar_large_sha BLOB REFERENCES blobs(sha);"
    "ALTER TABLE users ADD COLUMN avatar_large_size INTEGER;"
    "CREATE TABLE sessions ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  user_id       INTEGER NOT NULL REFERENCES users(id),"
    "  secret_hash   BLOB    NOT NULL CHECK (length(secret_hash) = 32),"
    "  created_at_ms INTEGER NOT NULL,"
    "  expires_at_ms INTEGER NOT NULL"
    ");"
    "CREATE INDEX sessions_by_user ON sessions(user_id, id);"
    "CREATE TABLE hub_meta ("
    "  key           TEXT PRIMARY KEY,"
    "  value         BLOB NOT NULL"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 4;";

// Direct messages (protocol v6): a DM is a channel naming its two users,
// lower id first (equal for notes to self). The unique index makes "the DM
// between A and B" a single row however many times it is opened. Its name
// ("@dm-<lo>-<hi>") only satisfies the NOT NULL UNIQUE column: it is never
// shown and can never collide with a #channel name ('@' is not allowed there).
static const char *const SDB_SCHEMA_V5 =
    "ALTER TABLE channels ADD COLUMN dm_user_lo INTEGER REFERENCES users(id);"
    "ALTER TABLE channels ADD COLUMN dm_user_hi INTEGER REFERENCES users(id);"
    "CREATE UNIQUE INDEX channels_by_dm_pair ON channels(dm_user_lo, dm_user_hi)"
    "  WHERE dm_user_lo IS NOT NULL;"
    "PRAGMA user_version = 5;";

// Password resets (v6): at most one live code per account, issued by the
// operator (clack_server --reset-code). Only its hash is kept; a code is
// deleted when used, when it expires, or when a newer one replaces it.
static const char *const SDB_SCHEMA_V6 =
    "CREATE TABLE password_resets ("
    "  user_id       INTEGER PRIMARY KEY REFERENCES users(id),"
    "  code_hash     BLOB    NOT NULL CHECK (length(code_hash) = 32),"
    "  created_at_ms INTEGER NOT NULL,"
    "  expires_at_ms INTEGER NOT NULL"
    ");"
    "PRAGMA user_version = 6;";

// Part 8: message storage moves to append-only mmap segment logs. Keep a tiny
// channel_blobs table for attachment visibility/GC and drop reactions' FK onto
// SQLite messages(id) so reactions work against segment-stored messages.
static const char *const SDB_SCHEMA_V7 =
    "CREATE TABLE channel_blobs ("
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  sha           BLOB    NOT NULL REFERENCES blobs(sha),"
    "  PRIMARY KEY (channel_id, sha)"
    ") WITHOUT ROWID;"
    "CREATE INDEX channel_blobs_by_sha ON channel_blobs(sha);"
    "INSERT OR IGNORE INTO channel_blobs (channel_id, sha)"
    "  SELECT channel_id, att_sha FROM messages WHERE att_sha IS NOT NULL;"
    "CREATE TABLE reactions_v7 ("
    "  message_id    INTEGER NOT NULL,"
    "  user_id       INTEGER NOT NULL REFERENCES users(id),"
    "  name          TEXT    NOT NULL,"
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  is_active     INTEGER NOT NULL,"
    "  seq           INTEGER NOT NULL UNIQUE,"
    "  PRIMARY KEY (message_id, user_id, name)"
    ") WITHOUT ROWID;"
    "INSERT INTO reactions_v7 (message_id, user_id, name, channel_id, is_active, seq)"
    "  SELECT message_id, user_id, name, channel_id, is_active, seq FROM reactions;"
    "DROP TABLE reactions;"
    "ALTER TABLE reactions_v7 RENAME TO reactions;"
    "CREATE INDEX reactions_by_channel_seq ON reactions(channel_id, seq);"
    "PRAGMA user_version = 7;";

// Part 9: E2EE public key directory (signed Ed25519 + X25519 bundles per user).
static const char *const SDB_SCHEMA_V8 =
    "ALTER TABLE users ADD COLUMN e2ee_ed25519_pk BLOB;"
    "ALTER TABLE users ADD COLUMN e2ee_x25519_pk BLOB;"
    "ALTER TABLE users ADD COLUMN e2ee_bundle_sig BLOB;"
    "PRAGMA user_version = 8;";

// Part 10: Sender Key distribution mailbox. Each row is one opaque,
// pairwise-sealed Sender Key addressed to one recipient; the hub never sees
// a chain key. Rows outlive a recipient's absence so an offline member can
// still decrypt the history of every epoch it was a member for.
static const char *const SDB_SCHEMA_V9 =
    "CREATE TABLE sender_key_dist ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  sender_id     INTEGER NOT NULL REFERENCES users(id),"
    "  recipient_id  INTEGER NOT NULL REFERENCES users(id),"
    "  epoch         INTEGER NOT NULL CHECK (epoch > 0),"
    "  ciphertext    BLOB    NOT NULL CHECK (length(ciphertext) BETWEEN 1 AND 512),"
    "  created_at_ms INTEGER NOT NULL,"
    "  UNIQUE (channel_id, sender_id, recipient_id, epoch)"
    ");"
    "CREATE INDEX sender_key_dist_by_recipient ON sender_key_dist(recipient_id, id);"
    "PRAGMA user_version = 9;";

// Part 12 (protocol v11): minimal zero-knowledge metadata for threads, edits,
// and deletion tombstones. Stores only numeric IDs, counts, timestamps, and
// flags — never plaintext.
static const char *const SDB_SCHEMA_V10 =
    "CREATE TABLE message_meta ("
    "  message_id           INTEGER PRIMARY KEY,"
    "  channel_id           INTEGER NOT NULL REFERENCES channels(id),"
    "  author_id            INTEGER NOT NULL REFERENCES users(id),"
    "  msg_kind             INTEGER NOT NULL DEFAULT 0,"
    "  parent_id            INTEGER NOT NULL DEFAULT 0,"
    "  target_message_id    INTEGER NOT NULL DEFAULT 0,"
    "  broadcast_to_channel INTEGER NOT NULL DEFAULT 0,"
    "  reply_count          INTEGER NOT NULL DEFAULT 0,"
    "  last_reply_at_ms     INTEGER NOT NULL DEFAULT 0,"
    "  edited_at_ms         INTEGER NOT NULL DEFAULT 0,"
    "  deleted              INTEGER NOT NULL DEFAULT 0"
    ");"
    "CREATE INDEX message_meta_by_channel ON message_meta(channel_id, message_id);"
    "CREATE INDEX message_meta_by_target ON message_meta(target_message_id);"
    "PRAGMA user_version = 10;";

// Part 13 (protocol v12): workspace invite codes. Only a domain-separated
// BLAKE2b hash of each code is stored (like reset codes): a leaked database
// yields no usable invites. creator_id 0 = the operator (CLI).
static const char *const SDB_SCHEMA_V11 =
    "CREATE TABLE invites ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  code_hash     BLOB NOT NULL UNIQUE,"
    "  creator_id    INTEGER NOT NULL DEFAULT 0,"
    "  created_at_ms INTEGER NOT NULL,"
    "  expires_at_ms INTEGER NOT NULL DEFAULT 0,"
    "  max_uses      INTEGER NOT NULL DEFAULT 0,"
    "  uses_count    INTEGER NOT NULL DEFAULT 0,"
    "  revoked       INTEGER NOT NULL DEFAULT 0"
    ");"
    "CREATE INDEX invites_by_creator ON invites(creator_id, id);"
    "CREATE TABLE invite_redemptions ("
    "  invite_id      INTEGER NOT NULL REFERENCES invites(id),"
    "  user_id        INTEGER NOT NULL REFERENCES users(id),"
    "  redeemed_at_ms INTEGER NOT NULL"
    ");"
    "PRAGMA user_version = 11;";

// Part 14A (protocol v13): channel pins (capped per channel by the hub) and
// per-(user, channel) read cursors. Ids only: message bodies stay ciphertext
// in the segment log. Typing indicators are ephemeral and never stored.
static const char *const SDB_SCHEMA_V12 =
    "CREATE TABLE pins ("
    "  channel_id   INTEGER NOT NULL,"
    "  message_id   INTEGER NOT NULL,"
    "  pinned_by    INTEGER NOT NULL,"
    "  pinned_at_ms INTEGER NOT NULL,"
    "  PRIMARY KEY (channel_id, message_id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE read_cursors ("
    "  channel_id   INTEGER NOT NULL,"
    "  user_id      INTEGER NOT NULL,"
    "  last_read_id INTEGER NOT NULL,"
    "  read_at_ms   INTEGER NOT NULL,"
    "  shared       INTEGER NOT NULL DEFAULT 0,"
    "  PRIMARY KEY (channel_id, user_id)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 12;";

// Part 14B (protocol v13): scheduled E2EE message queue and per-user
// encrypted personal bookmark/reminder sync blob.
static const char *const SDB_SCHEMA_V13 =
    "CREATE TABLE scheduled_messages ("
    "  id                   INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  user_id              INTEGER NOT NULL REFERENCES users(id),"
    "  channel_id           INTEGER NOT NULL REFERENCES channels(id),"
    "  deliver_at_ms        INTEGER NOT NULL,"
    "  created_at_ms        INTEGER NOT NULL,"
    "  parent_id            INTEGER NOT NULL DEFAULT 0,"
    "  broadcast_to_channel INTEGER NOT NULL DEFAULT 0,"
    "  has_blob             INTEGER NOT NULL DEFAULT 0,"
    "  blob_sha             BLOB,"
    "  blob_size            INTEGER NOT NULL DEFAULT 0,"
    "  ciphertext           BLOB    NOT NULL CHECK (length(ciphertext) BETWEEN 1 AND 16384)"
    ");"
    "CREATE INDEX scheduled_by_due ON scheduled_messages(deliver_at_ms, id);"
    "CREATE INDEX scheduled_by_user ON scheduled_messages(user_id, deliver_at_ms, id);"
    "CREATE TABLE user_bookmarks ("
    "  user_id       INTEGER PRIMARY KEY REFERENCES users(id),"
    "  version       INTEGER NOT NULL,"
    "  updated_at_ms INTEGER NOT NULL,"
    "  blob          BLOB    NOT NULL CHECK (length(blob) BETWEEN 1 AND 32000)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 13;";

// Part 15 (protocol v14): rich profile extras (stored in their validated wire
// form and re-checked on load), account deletion (the row and its name stay
// so ids and history remain consistent), user groups (members as big-endian
// u64 ids, at most 256), TOTP 2FA (recovery codes hashed, the last accepted
// step and the failure window persisted so a restart forgives nothing) and
// the opaque recovery-key identity backup.
static const char *const SDB_SCHEMA_V14 =
    "ALTER TABLE users ADD COLUMN profile_extras BLOB;"
    "ALTER TABLE users ADD COLUMN deactivated_at_ms INTEGER;"
    "CREATE TABLE user_groups ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  name          TEXT    NOT NULL UNIQUE,"
    "  creator_id    INTEGER NOT NULL REFERENCES users(id),"
    "  created_at_ms INTEGER NOT NULL,"
    "  members       BLOB    NOT NULL CHECK (length(members) % 8 = 0 AND length(members) <= 2048)"
    ");"
    "CREATE TABLE user_totp ("
    "  user_id        INTEGER PRIMARY KEY REFERENCES users(id),"
    "  secret         BLOB    NOT NULL CHECK (length(secret) = 20),"
    "  is_enabled     INTEGER NOT NULL DEFAULT 0,"
    "  last_step      INTEGER NOT NULL DEFAULT 0,"
    "  fail_count     INTEGER NOT NULL DEFAULT 0,"
    "  fail_window_ms INTEGER NOT NULL DEFAULT 0"
    ") WITHOUT ROWID;"
    "CREATE TABLE totp_recovery_codes ("
    "  user_id   INTEGER NOT NULL REFERENCES users(id),"
    "  code_hash BLOB    NOT NULL CHECK (length(code_hash) = 32),"
    "  PRIMARY KEY (user_id, code_hash)"
    ") WITHOUT ROWID;"
    "CREATE TABLE key_backups ("
    "  user_id       INTEGER PRIMARY KEY REFERENCES users(id),"
    "  updated_at_ms INTEGER NOT NULL,"
    "  blob          BLOB    NOT NULL CHECK (length(blob) BETWEEN 1 AND 1024)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 14;";

// Part 16 (protocol v15): channel kind (0 named, 1 DM, 2 group DM),
// visibility (existing channels were invite-only, so they become private;
// the server's own #general becomes public), topic, description, archive
// and delete marks (a deleted row keeps its id; its name is freed), the
// member epoch (bumped on every departure), guest accounts and guest
// invites, the per-channel E2EE document log and the sealed sidebar layout.
static const char *const SDB_SCHEMA_V15 =
    "ALTER TABLE channels ADD COLUMN kind INTEGER NOT NULL DEFAULT 0;"
    "UPDATE channels SET kind = 1 WHERE dm_user_lo IS NOT NULL;"
    "ALTER TABLE channels ADD COLUMN visibility INTEGER NOT NULL DEFAULT 1;"
    "UPDATE channels SET visibility = 0 WHERE created_by IS NULL AND kind = 0;"
    "ALTER TABLE channels ADD COLUMN topic TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE channels ADD COLUMN description TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE channels ADD COLUMN archived_at_ms INTEGER;"
    "ALTER TABLE channels ADD COLUMN deleted_at_ms INTEGER;"
    "ALTER TABLE channels ADD COLUMN member_epoch INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE users ADD COLUMN guest_kind INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE users ADD COLUMN remote_global_id INTEGER;"
    "ALTER TABLE invites ADD COLUMN guest_kind INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE invites ADD COLUMN guest_channels BLOB;"
    "CREATE TABLE docs ("
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  doc_id        INTEGER NOT NULL,"
    "  doc_kind      INTEGER NOT NULL,"
    "  creator_id    INTEGER NOT NULL REFERENCES users(id),"
    "  created_at_ms INTEGER NOT NULL,"
    "  op_count      INTEGER NOT NULL DEFAULT 0,"
    "  PRIMARY KEY (channel_id, doc_id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE doc_ops ("
    "  id            INTEGER PRIMARY KEY,"
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  seq           INTEGER NOT NULL,"
    "  doc_id        INTEGER NOT NULL,"
    "  doc_kind      INTEGER NOT NULL,"
    "  author_id     INTEGER NOT NULL REFERENCES users(id),"
    "  recipient_id  INTEGER NOT NULL DEFAULT 0,"
    "  key_id        INTEGER NOT NULL,"
    "  client_nonce  INTEGER NOT NULL,"
    "  sent_at_ms    INTEGER NOT NULL,"
    "  member_epoch  INTEGER NOT NULL,"
    "  ciphertext    BLOB    NOT NULL CHECK (length(ciphertext) BETWEEN 1 AND 16384)"
    ");"
    "CREATE UNIQUE INDEX doc_ops_by_channel ON doc_ops(channel_id, seq);"
    "CREATE TABLE user_sidebar ("
    "  user_id       INTEGER PRIMARY KEY REFERENCES users(id),"
    "  version       INTEGER NOT NULL,"
    "  updated_at_ms INTEGER NOT NULL,"
    "  blob          BLOB    NOT NULL CHECK (length(blob) BETWEEN 1 AND 16000)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 15;";

// Part 21 (protocol v19): roles (0 member, 1 admin, 2 owner; guests keep
// guest_kind), admin bans (reversible, unlike the owner's own deletion),
// per-user quota overrides (0 = the hub default), the identity provider
// subject an SSO account signs in as, channel posting policy and managers,
// the append-only hash-chained audit log (triggers refuse UPDATE and DELETE),
// reported messages (the decrypted copy stays sealed to the admins' keys),
// retention rules (channel 0 = the workspace default) and information
// barriers between two user groups (lower group id first).
static const char *const SDB_SCHEMA_V16 =
    "ALTER TABLE users ADD COLUMN role INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE users ADD COLUMN banned_at_ms INTEGER;"
    "ALTER TABLE users ADD COLUMN quota_bytes INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE users ADD COLUMN sso_subject TEXT;"
    "CREATE UNIQUE INDEX users_by_sso_subject ON users(sso_subject) WHERE sso_subject IS NOT NULL;"
    "ALTER TABLE channels ADD COLUMN posting_policy INTEGER NOT NULL DEFAULT 0;"
    "CREATE TABLE channel_managers ("
    "  channel_id INTEGER NOT NULL REFERENCES channels(id),"
    "  user_id    INTEGER NOT NULL REFERENCES users(id),"
    "  PRIMARY KEY (channel_id, user_id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE audit_logs ("
    "  id          INTEGER PRIMARY KEY,"
    "  at_ms       INTEGER NOT NULL,"
    "  actor_id    INTEGER NOT NULL,"
    "  action      INTEGER NOT NULL,"
    "  target_kind INTEGER NOT NULL,"
    "  target_id   INTEGER NOT NULL,"
    "  detail      TEXT    NOT NULL DEFAULT '' CHECK (length(CAST(detail AS BLOB)) <= 200),"
    "  prev_hash   BLOB    NOT NULL CHECK (length(prev_hash) = 32),"
    "  hash        BLOB    NOT NULL CHECK (length(hash) = 32)"
    ");"
    "CREATE INDEX audit_logs_by_actor ON audit_logs(actor_id, id);"
    "CREATE TRIGGER audit_logs_no_update BEFORE UPDATE ON audit_logs"
    "  BEGIN SELECT RAISE(ABORT, 'audit_logs is append-only'); END;"
    "CREATE TRIGGER audit_logs_no_delete BEFORE DELETE ON audit_logs"
    "  BEGIN SELECT RAISE(ABORT, 'audit_logs is append-only'); END;"
    "CREATE TABLE reports ("
    "  id             INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  channel_id     INTEGER NOT NULL,"
    "  message_id     INTEGER NOT NULL,"
    "  reporter_id    INTEGER NOT NULL REFERENCES users(id),"
    "  author_id      INTEGER NOT NULL,"
    "  reason         INTEGER NOT NULL,"
    "  note           TEXT    NOT NULL DEFAULT '',"
    "  sealed         BLOB    CHECK (sealed IS NULL OR length(sealed) <= 16384),"
    "  status         INTEGER NOT NULL DEFAULT 0,"
    "  action         INTEGER NOT NULL DEFAULT 0,"
    "  created_at_ms  INTEGER NOT NULL,"
    "  resolved_at_ms INTEGER NOT NULL DEFAULT 0,"
    "  resolved_by    INTEGER NOT NULL DEFAULT 0,"
    "  UNIQUE (message_id, reporter_id)"
    ");"
    "CREATE INDEX reports_by_status ON reports(status, id);"
    "CREATE TABLE retention_rules ("
    "  channel_id INTEGER PRIMARY KEY,"
    "  days       INTEGER NOT NULL CHECK (days >= 0)"
    ");"
    "CREATE TABLE info_barriers ("
    "  group_a       INTEGER NOT NULL,"
    "  group_b       INTEGER NOT NULL,"
    "  created_at_ms INTEGER NOT NULL,"
    "  PRIMARY KEY (group_a, group_b),"
    "  CHECK (group_a < group_b)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 16;";


static const char *const SDB_SQL[SDB_STMT_COUNT] = {
    [SDB_STMT_LOAD_USERS] =
        "SELECT id, name, token_hash, password_hash IS NOT NULL, display_name, status, bio, profile_rev,"
        " avatar_small_sha, avatar_small_size, avatar_large_sha, avatar_large_size,"
        " e2ee_ed25519_pk, e2ee_x25519_pk, e2ee_bundle_sig, profile_extras, deactivated_at_ms, guest_kind,"
        " remote_global_id FROM users ORDER BY id;",
    [SDB_STMT_LOAD_CHANNELS] =
        "SELECT id, name, dm_user_lo, dm_user_hi, created_by, kind, visibility, topic, description,"
        " archived_at_ms IS NOT NULL, deleted_at_ms IS NOT NULL, member_epoch, created_at_ms"
        " FROM channels ORDER BY id;",
    [SDB_STMT_LOAD_MEMBERS] = "SELECT channel_id, user_id FROM channel_members;",
    [SDB_STMT_INSERT_USER] =
        "INSERT INTO users (name, token_hash, created_at_ms, password_hash) VALUES (?1, ?2, ?3, ?4);",
    [SDB_STMT_INSERT_CHANNEL] =
        "INSERT INTO channels (name, created_by, created_at_ms, visibility) VALUES (?1, ?2, ?3, ?4);",
    [SDB_STMT_INSERT_DM_CHANNEL] =
        "INSERT INTO channels (name, created_by, created_at_ms, dm_user_lo, dm_user_hi, kind) "
        "VALUES (?1, ?2, ?3, ?4, ?5, 1);",
    [SDB_STMT_INSERT_MEMBER] =
        "INSERT OR IGNORE INTO channel_members (channel_id, user_id, joined_at_ms) "
        "VALUES (?1, ?2, ?3);",
    [SDB_STMT_MESSAGES_AFTER] =
        "SELECT id, author_id, body, sent_at_ms, att_sha, att_size, att_kind, att_width,"
        " att_height, att_duration_ms, att_name FROM messages "
        "WHERE channel_id = ?1 AND id > ?2 ORDER BY id LIMIT ?3;",
    [SDB_STMT_INSERT_BLOB] =
        "INSERT OR IGNORE INTO blobs (sha, size, created_at_ms) VALUES (?1, ?2, ?3);",
    [SDB_STMT_INSERT_BLOB_OWNER] =
        "INSERT OR IGNORE INTO blob_owners (sha, user_id) VALUES (?1, ?2);",
    [SDB_STMT_BLOB_OWNED] =
        "SELECT b.size FROM blob_owners o JOIN blobs b ON b.sha = o.sha "
        "WHERE o.sha = ?1 AND o.user_id = ?2;",
    // Visible = you uploaded it, it is attached to a message in a channel
    // you belong to, or it is a custom emote (emotes are hub-wide, like the
    // user directory). Anything else gets the same "no such blob" answer.
    [SDB_STMT_BLOB_VISIBLE] =
        "SELECT 1 FROM blob_owners WHERE sha = ?1 AND user_id = ?2 "
        "UNION ALL "
        "SELECT 1 FROM channel_blobs cb JOIN channel_members cm ON cm.channel_id = cb.channel_id "
        "WHERE cb.sha = ?1 AND cm.user_id = ?2 "
        "UNION ALL "
        "SELECT 1 FROM emotes WHERE sha = ?1 "
        "UNION ALL "
        "SELECT 1 FROM users WHERE avatar_small_sha = ?1 OR avatar_large_sha = ?1 LIMIT 1;",
    [SDB_STMT_LOAD_EMOTES] = "SELECT id, name, sha, size, creator_id FROM emotes ORDER BY id;",
    [SDB_STMT_INSERT_EMOTE] =
        "INSERT INTO emotes (name, sha, size, creator_id, created_at_ms) VALUES (?1, ?2, ?3, ?4, ?5);",
    [SDB_STMT_REACTION_ACTIVE] =
        "SELECT is_active FROM reactions WHERE message_id = ?1 AND user_id = ?2 AND name = ?3;",
    [SDB_STMT_REACTION_NAMES] =
        "SELECT COUNT(DISTINCT name), COALESCE(MAX(name = ?2), 0) FROM reactions "
        "WHERE message_id = ?1 AND is_active = 1;",
    [SDB_STMT_SET_REACTION] =
        "INSERT INTO reactions (message_id, user_id, name, channel_id, is_active, seq) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6) "
        "ON CONFLICT (message_id, user_id, name) DO UPDATE SET is_active = excluded.is_active,"
        " seq = excluded.seq;",
    [SDB_STMT_MAX_REACTION_SEQ] = "SELECT COALESCE(MAX(seq), 0) FROM reactions;",
    [SDB_STMT_REACTIONS_AFTER] =
        "SELECT seq, message_id, user_id, name, is_active FROM reactions "
        "WHERE channel_id = ?1 AND seq > ?2 ORDER BY seq LIMIT ?3;",
    // --- Part 5: accounts and profiles ---
    [SDB_STMT_META_GET] = "SELECT value FROM hub_meta WHERE key = ?1;",
    [SDB_STMT_META_SET] = "INSERT OR REPLACE INTO hub_meta (key, value) VALUES (?1, ?2);",
    [SDB_STMT_PASSWORD_HASH] = "SELECT password_hash FROM users WHERE id = ?1;",
    [SDB_STMT_SET_PASSWORD] = "UPDATE users SET password_hash = ?2 WHERE id = ?1;",
    [SDB_STMT_SET_PROFILE] =
        "UPDATE users SET display_name = ?2, status = ?3, bio = ?4, profile_rev = ?5 WHERE id = ?1;",
    [SDB_STMT_SET_AVATAR] =
        "UPDATE users SET avatar_small_sha = ?2, avatar_small_size = ?3, avatar_large_sha = ?4,"
        " avatar_large_size = ?5, profile_rev = ?6 WHERE id = ?1;",
    [SDB_STMT_INSERT_SESSION] =
        "INSERT INTO sessions (user_id, secret_hash, created_at_ms, expires_at_ms) VALUES (?1, ?2, ?3, ?4);",
    [SDB_STMT_FIND_SESSION] = "SELECT user_id, secret_hash, expires_at_ms FROM sessions WHERE id = ?1;",
    [SDB_STMT_DELETE_SESSION] = "DELETE FROM sessions WHERE id = ?1;",
    [SDB_STMT_REFRESH_SESSION] = "UPDATE sessions SET secret_hash = ?2, expires_at_ms = ?3 WHERE id = ?1;",
    [SDB_STMT_DELETE_USER_SESSIONS] = "DELETE FROM sessions WHERE user_id = ?1;",
    [SDB_STMT_USER_ID_BY_NAME] = "SELECT id FROM users WHERE name = ?1;",
    [SDB_STMT_SET_RESET] =
        "INSERT OR REPLACE INTO password_resets (user_id, code_hash, created_at_ms, expires_at_ms)"
        " VALUES (?1, ?2, ?3, ?4);",
    [SDB_STMT_FIND_RESET] = "SELECT code_hash, expires_at_ms FROM password_resets WHERE user_id = ?1;",
    [SDB_STMT_DELETE_RESET] = "DELETE FROM password_resets WHERE user_id = ?1;",
    [SDB_STMT_PRUNE_EXPIRED] = "DELETE FROM sessions WHERE expires_at_ms <= ?1;",
    // Keeps a user's newest ?2 sessions (oldest devices are signed out).
    [SDB_STMT_PRUNE_USER_SESSIONS] =
        "DELETE FROM sessions WHERE user_id = ?1 AND id NOT IN "
        "(SELECT id FROM sessions WHERE user_id = ?1 ORDER BY id DESC LIMIT ?2);",
    [SDB_STMT_BLOB_REFERENCED] =
        "SELECT 1 FROM channel_blobs WHERE sha = ?1 "
        "UNION ALL SELECT 1 FROM emotes WHERE sha = ?1 "
        "UNION ALL SELECT 1 FROM users WHERE avatar_small_sha = ?1 OR avatar_large_sha = ?1 LIMIT 1;",
    [SDB_STMT_DELETE_BLOB_OWNERS] = "DELETE FROM blob_owners WHERE sha = ?1;",
    [SDB_STMT_DELETE_BLOB] = "DELETE FROM blobs WHERE sha = ?1;",
    [SDB_STMT_INSERT_CHANNEL_BLOB] =
        "INSERT OR IGNORE INTO channel_blobs (channel_id, sha) VALUES (?1, ?2);",
    [SDB_STMT_MAX_MESSAGE_ID] = "SELECT COALESCE(MAX(id), 0) FROM messages;",
    [SDB_STMT_LOAD_USER_BLOB_BYTES] =
        "SELECT o.user_id, SUM(b.size) FROM blob_owners o JOIN blobs b ON b.sha = o.sha "
        "GROUP BY o.user_id;",
    [SDB_STMT_SET_USER_E2EE_KEY] =
        "UPDATE users SET e2ee_ed25519_pk = ?2, e2ee_x25519_pk = ?3, e2ee_bundle_sig = ?4 "
        "WHERE id = ?1;",
    // --- Part 10 ---
    [SDB_STMT_DELETE_MEMBER] = "DELETE FROM channel_members WHERE channel_id = ?1 AND user_id = ?2;",
    // A re-sent epoch replaces the old row (and gets a new id, so it is
    // delivered again on the next bootstrap).
    [SDB_STMT_PUT_SENDER_KEY] =
        "INSERT OR REPLACE INTO sender_key_dist"
        " (channel_id, sender_id, recipient_id, epoch, ciphertext, created_at_ms)"
        " VALUES (?1, ?2, ?3, ?4, ?5, ?6);",
    // Keeps only the newest ?4 epochs per (channel, sender, recipient).
    [SDB_STMT_PRUNE_SENDER_KEYS] =
        "DELETE FROM sender_key_dist WHERE channel_id = ?1 AND sender_id = ?2 AND recipient_id = ?3"
        " AND id NOT IN (SELECT id FROM sender_key_dist WHERE channel_id = ?1 AND sender_id = ?2"
        " AND recipient_id = ?3 ORDER BY id DESC LIMIT ?4);",
    [SDB_STMT_NEXT_SENDER_KEY] =
        "SELECT id, channel_id, sender_id, epoch, ciphertext FROM sender_key_dist"
        " WHERE recipient_id = ?1 AND id > ?2 ORDER BY id LIMIT 1;",
    [SDB_STMT_DELETE_MEMBER_SENDER_KEYS] =
        "DELETE FROM sender_key_dist WHERE channel_id = ?1 AND (sender_id = ?2 OR recipient_id = ?2);",
    // --- Part 12 (protocol v11) ---
    [SDB_STMT_INSERT_MSG_META] =
        "INSERT OR REPLACE INTO message_meta"
        " (message_id, channel_id, author_id, msg_kind, parent_id, target_message_id,"
        "  broadcast_to_channel, reply_count, last_reply_at_ms, edited_at_ms, deleted)"
        " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, 0, 0, 0, 0);",
    [SDB_STMT_GET_MSG_META] =
        "SELECT message_id, channel_id, author_id, msg_kind, parent_id, target_message_id,"
        " broadcast_to_channel, reply_count, last_reply_at_ms, edited_at_ms, deleted"
        " FROM message_meta WHERE message_id = ?1;",
    [SDB_STMT_BUMP_THREAD_REPLY] =
        "UPDATE message_meta SET reply_count = reply_count + 1,"
        " last_reply_at_ms = CASE WHEN ?2 > last_reply_at_ms THEN ?2 ELSE last_reply_at_ms END"
        " WHERE message_id = ?1;",
    [SDB_STMT_DEC_THREAD_REPLY] =
        "UPDATE message_meta SET reply_count = CASE WHEN reply_count > 0 THEN reply_count - 1 ELSE 0 END"
        " WHERE message_id = ?1;",
    [SDB_STMT_MARK_MSG_EDITED] =
        "UPDATE message_meta SET edited_at_ms = ?2 WHERE message_id = ?1 AND deleted = 0;",
    [SDB_STMT_MARK_MSG_DELETED] =
        "UPDATE message_meta SET deleted = 1 WHERE message_id = ?1;",
    [SDB_STMT_RECORD_REDACTED] =
        "SELECT 1 FROM message_meta m WHERE m.message_id = ?1 AND ("
        "  m.deleted = 1 OR"
        "  (m.msg_kind = 1 AND EXISTS ("
        "    SELECT 1 FROM message_meta t WHERE t.message_id = m.target_message_id AND t.deleted = 1"
        "  ))"
        ") LIMIT 1;",
    // --- Part 13 (protocol v12): invites ---
    [SDB_STMT_INSERT_INVITE] =
        "INSERT INTO invites (code_hash, creator_id, created_at_ms, expires_at_ms, max_uses)"
        " VALUES (?1, ?2, ?3, ?4, ?5);",
    [SDB_STMT_FIND_INVITE] =
        "SELECT id, code_hash, creator_id, created_at_ms, expires_at_ms, max_uses, uses_count, revoked"
        " FROM invites WHERE code_hash = ?1;",
    // One statement: SQLite applies it atomically, so two registrations can
    // never both take the last use of an invite.
    [SDB_STMT_REDEEM_INVITE] =
        "UPDATE invites SET uses_count = uses_count + 1"
        " WHERE code_hash = ?1 AND revoked = 0 AND (expires_at_ms = 0 OR expires_at_ms > ?2)"
        " AND (max_uses = 0 OR uses_count < max_uses);",
    [SDB_STMT_INSERT_REDEMPTION] =
        "INSERT INTO invite_redemptions (invite_id, user_id, redeemed_at_ms) VALUES (?1, ?2, ?3);",
    [SDB_STMT_REVOKE_INVITE] =
        "UPDATE invites SET revoked = 1 WHERE id = ?1 AND (?2 = 0 OR creator_id = ?2);",
    [SDB_STMT_REVOKE_INVITE_BY_HASH] = "UPDATE invites SET revoked = 1 WHERE code_hash = ?1;",
    [SDB_STMT_LIST_INVITES] =
        "SELECT id, code_hash, creator_id, created_at_ms, expires_at_ms, max_uses, uses_count, revoked"
        " FROM invites WHERE (?1 = 0 OR creator_id = ?1) AND id > ?2 ORDER BY id LIMIT ?3;",
    [SDB_STMT_PING] = "SELECT 1;",
    [SDB_STMT_BLOB_TOTALS] = "SELECT COUNT(*), COALESCE(SUM(size), 0) FROM blobs;",
    [SDB_STMT_COUNT_PINS] = "SELECT COUNT(*) FROM pins WHERE channel_id = ?1;",
    [SDB_STMT_INSERT_PIN] =
        "INSERT INTO pins (channel_id, message_id, pinned_by, pinned_at_ms) VALUES (?1, ?2, ?3, ?4)"
        " ON CONFLICT (channel_id, message_id) DO NOTHING;",
    [SDB_STMT_DELETE_PIN] = "DELETE FROM pins WHERE channel_id = ?1 AND message_id = ?2;",
    [SDB_STMT_PINS_AFTER] =
        "SELECT message_id, pinned_by, pinned_at_ms FROM pins WHERE channel_id = ?1 AND message_id > ?2"
        " ORDER BY message_id LIMIT ?3;",
    [SDB_STMT_SET_READ_CURSOR] =
        "INSERT INTO read_cursors (channel_id, user_id, last_read_id, read_at_ms, shared)"
        " VALUES (?1, ?2, ?3, ?4, ?5) ON CONFLICT (channel_id, user_id) DO UPDATE SET"
        " last_read_id = excluded.last_read_id, read_at_ms = excluded.read_at_ms, shared = excluded.shared;",
    [SDB_STMT_READ_CURSORS_AFTER] =
        "SELECT user_id, last_read_id, read_at_ms, shared FROM read_cursors WHERE channel_id = ?1"
        " AND user_id > ?2 AND (user_id = ?3 OR shared = 1) ORDER BY user_id LIMIT ?4;",
    [SDB_STMT_DELETE_MEMBER_CURSOR] = "DELETE FROM read_cursors WHERE channel_id = ?1 AND user_id = ?2;",
    // --- Part 14B (protocol v13): scheduled messages & user bookmarks ---
    [SDB_STMT_COUNT_USER_SCHEDULED] = "SELECT COUNT(*) FROM scheduled_messages WHERE user_id = ?1;",
    [SDB_STMT_INSERT_SCHEDULED] =
        "INSERT INTO scheduled_messages"
        " (user_id, channel_id, deliver_at_ms, created_at_ms, parent_id, broadcast_to_channel,"
        "  has_blob, blob_sha, blob_size, ciphertext)"
        " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10);",
    [SDB_STMT_DELETE_SCHEDULED_OWN] =
        "DELETE FROM scheduled_messages WHERE id = ?1 AND user_id = ?2;",
    [SDB_STMT_DELETE_SCHEDULED_BY_ID] = "DELETE FROM scheduled_messages WHERE id = ?1;",
    [SDB_STMT_LIST_USER_SCHEDULED] =
        "SELECT id, channel_id, deliver_at_ms, created_at_ms, parent_id, broadcast_to_channel,"
        " has_blob, blob_sha, blob_size FROM scheduled_messages"
        " WHERE user_id = ?1 ORDER BY deliver_at_ms, id LIMIT ?2;",
    [SDB_STMT_NEXT_SCHEDULED_DUE] =
        "SELECT COALESCE(MIN(deliver_at_ms), 0) FROM scheduled_messages;",
    [SDB_STMT_NEXT_DUE_SCHEDULED] =
        "SELECT id, user_id, channel_id, deliver_at_ms, created_at_ms, parent_id,"
        " broadcast_to_channel, has_blob, blob_sha, blob_size, ciphertext"
        " FROM scheduled_messages WHERE deliver_at_ms <= ?1 ORDER BY deliver_at_ms, id LIMIT 1;",
    [SDB_STMT_GET_USER_BOOKMARKS] =
        "SELECT version, updated_at_ms, blob FROM user_bookmarks WHERE user_id = ?1;",
    [SDB_STMT_SET_USER_BOOKMARKS] =
        "INSERT INTO user_bookmarks (user_id, version, updated_at_ms, blob)"
        " VALUES (?1, ?2, ?3, ?4)"
        " ON CONFLICT (user_id) DO UPDATE SET"
        " version = excluded.version, updated_at_ms = excluded.updated_at_ms, blob = excluded.blob;",
    // Part 15 (protocol v14).
    [SDB_STMT_SET_PROFILE_EXTRAS] = "UPDATE users SET profile_extras = ?2, profile_rev = ?3 WHERE id = ?1;",
    [SDB_STMT_DEACTIVATE_USER] =
        "UPDATE users SET password_hash = NULL, token_hash = ?2, display_name = '', status = '', bio = '',"
        " profile_extras = NULL, avatar_small_sha = NULL, avatar_small_size = NULL, avatar_large_sha = NULL,"
        " avatar_large_size = NULL, e2ee_ed25519_pk = NULL, e2ee_x25519_pk = NULL, e2ee_bundle_sig = NULL,"
        " profile_rev = ?3, deactivated_at_ms = ?4 WHERE id = ?1;",
    [SDB_STMT_DELETE_USER_MEMBERSHIPS] = "DELETE FROM channel_members WHERE user_id = ?1;",
    [SDB_STMT_DELETE_USER_CURSORS] = "DELETE FROM read_cursors WHERE user_id = ?1;",
    [SDB_STMT_DELETE_USER_SCHEDULED] = "DELETE FROM scheduled_messages WHERE user_id = ?1;",
    [SDB_STMT_DELETE_USER_BOOKMARKS] = "DELETE FROM user_bookmarks WHERE user_id = ?1;",
    [SDB_STMT_DELETE_USER_SENDER_KEYS] = "DELETE FROM sender_key_dist WHERE sender_id = ?1 OR recipient_id = ?1;",
    [SDB_STMT_LOAD_USER_GROUPS] = "SELECT id, name, creator_id, members FROM user_groups ORDER BY id;",
    [SDB_STMT_INSERT_USER_GROUP] =
        "INSERT INTO user_groups (name, creator_id, created_at_ms, members) VALUES (?1, ?2, ?3, ?4);",
    [SDB_STMT_UPDATE_USER_GROUP] = "UPDATE user_groups SET name = ?2, members = ?3 WHERE id = ?1;",
    [SDB_STMT_DELETE_USER_GROUP] = "DELETE FROM user_groups WHERE id = ?1;",
    [SDB_STMT_GET_TOTP] =
        "SELECT secret, is_enabled, last_step, fail_count, fail_window_ms FROM user_totp WHERE user_id = ?1;",
    [SDB_STMT_SET_TOTP_PENDING] =
        "INSERT INTO user_totp (user_id, secret, is_enabled, last_step, fail_count, fail_window_ms)"
        " VALUES (?1, ?2, 0, 0, 0, 0)"
        " ON CONFLICT (user_id) DO UPDATE SET secret = excluded.secret, last_step = 0"
        " WHERE user_totp.is_enabled = 0;",
    [SDB_STMT_UPDATE_TOTP_STATE] =
        "UPDATE user_totp SET is_enabled = ?2, last_step = ?3, fail_count = ?4, fail_window_ms = ?5"
        " WHERE user_id = ?1;",
    [SDB_STMT_DELETE_TOTP] = "DELETE FROM user_totp WHERE user_id = ?1;",
    [SDB_STMT_DELETE_RECOVERY_CODES] = "DELETE FROM totp_recovery_codes WHERE user_id = ?1;",
    [SDB_STMT_INSERT_RECOVERY_CODE] =
        "INSERT OR IGNORE INTO totp_recovery_codes (user_id, code_hash) VALUES (?1, ?2);",
    [SDB_STMT_TAKE_RECOVERY_CODE] = "DELETE FROM totp_recovery_codes WHERE user_id = ?1 AND code_hash = ?2;",
    [SDB_STMT_GET_KEY_BACKUP] = "SELECT updated_at_ms, blob FROM key_backups WHERE user_id = ?1;",
    [SDB_STMT_SET_KEY_BACKUP] =
        "INSERT INTO key_backups (user_id, updated_at_ms, blob) VALUES (?1, ?2, ?3)"
        " ON CONFLICT (user_id) DO UPDATE SET updated_at_ms = excluded.updated_at_ms, blob = excluded.blob;",
    // --- Part 16 (protocol v15) ---
    [SDB_STMT_INSERT_GROUP_DM] =
        "INSERT INTO channels (name, created_by, created_at_ms, kind, visibility) VALUES (?1, ?2, ?3, 2, 1);",
    [SDB_STMT_SET_CHANNEL_NAME] = "UPDATE channels SET name = ?2 WHERE id = ?1;",
    [SDB_STMT_SET_CHANNEL_TOPIC] = "UPDATE channels SET topic = ?2 WHERE id = ?1;",
    [SDB_STMT_SET_CHANNEL_DESCRIPTION] = "UPDATE channels SET description = ?2 WHERE id = ?1;",
    [SDB_STMT_SET_CHANNEL_VISIBILITY] = "UPDATE channels SET visibility = ?2 WHERE id = ?1;",
    [SDB_STMT_SET_CHANNEL_ARCHIVED] = "UPDATE channels SET archived_at_ms = ?2 WHERE id = ?1;",
    [SDB_STMT_CONVERT_GROUP_DM] =
        "UPDATE channels SET kind = 0, visibility = 1, name = ?2, created_by = ?3 WHERE id = ?1 AND kind = 2;",
    [SDB_STMT_MARK_CHANNEL_DELETED] = "UPDATE channels SET deleted_at_ms = ?2, name = ?3 WHERE id = ?1;",
    [SDB_STMT_DELETE_CHANNEL_MEMBERS] = "DELETE FROM channel_members WHERE channel_id = ?1;",
    [SDB_STMT_DELETE_CHANNEL_PINS] = "DELETE FROM pins WHERE channel_id = ?1;",
    [SDB_STMT_DELETE_CHANNEL_CURSORS] = "DELETE FROM read_cursors WHERE channel_id = ?1;",
    [SDB_STMT_DELETE_CHANNEL_SENDER_KEYS] = "DELETE FROM sender_key_dist WHERE channel_id = ?1;",
    [SDB_STMT_DELETE_CHANNEL_DOCS] = "DELETE FROM docs WHERE channel_id = ?1;",
    [SDB_STMT_DELETE_CHANNEL_DOC_OPS] = "DELETE FROM doc_ops WHERE channel_id = ?1;",
    [SDB_STMT_BUMP_MEMBER_EPOCH] = "UPDATE channels SET member_epoch = member_epoch + 1 WHERE id = ?1;",
    [SDB_STMT_DOC_INFO] = "SELECT doc_kind, op_count FROM docs WHERE channel_id = ?1 AND doc_id = ?2;",
    [SDB_STMT_INSERT_DOC] =
        "INSERT INTO docs (channel_id, doc_id, doc_kind, creator_id, created_at_ms) VALUES (?1, ?2, ?3, ?4, ?5);",
    [SDB_STMT_BUMP_DOC_OPS] = "UPDATE docs SET op_count = op_count + 1 WHERE channel_id = ?1 AND doc_id = ?2;",
    [SDB_STMT_INSERT_DOC_OP] =
        "INSERT INTO doc_ops (channel_id, seq, doc_id, doc_kind, author_id, recipient_id, key_id, client_nonce,"
        " sent_at_ms, member_epoch, ciphertext) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11);",
    [SDB_STMT_DOC_OPS_AFTER] =
        "SELECT seq, doc_id, doc_kind, author_id, recipient_id, key_id, client_nonce, sent_at_ms, member_epoch,"
        " ciphertext FROM doc_ops WHERE channel_id = ?1 AND seq > ?2 ORDER BY seq LIMIT ?3;",
    [SDB_STMT_LOAD_CHANNEL_DOCS] =
        "SELECT d.channel_id, COUNT(*), COALESCE((SELECT MAX(o.seq) FROM doc_ops o"
        " WHERE o.channel_id = d.channel_id), 0) FROM docs d GROUP BY d.channel_id;",
    [SDB_STMT_GET_USER_SIDEBAR] = "SELECT version, updated_at_ms, blob FROM user_sidebar WHERE user_id = ?1;",
    [SDB_STMT_SET_USER_SIDEBAR] =
        "INSERT OR REPLACE INTO user_sidebar (user_id, version, updated_at_ms, blob) VALUES (?1, ?2, ?3, ?4);",
    [SDB_STMT_DELETE_USER_SIDEBAR] = "DELETE FROM user_sidebar WHERE user_id = ?1;",
    [SDB_STMT_SET_USER_GUEST] = "UPDATE users SET guest_kind = ?2 WHERE id = ?1;",
    // A remote (federated) person: no password, so no way to sign in as them.
    [SDB_STMT_INSERT_REMOTE_USER] =
        "INSERT INTO users (name, token_hash, created_at_ms, password_hash, remote_global_id)"
        " VALUES (?1, ?2, ?3, NULL, ?4);",
    [SDB_STMT_SET_INVITE_GUEST] = "UPDATE invites SET guest_kind = ?2, guest_channels = ?3 WHERE id = ?1;",
    [SDB_STMT_INVITE_GUEST] = "SELECT guest_kind, guest_channels FROM invites WHERE code_hash = ?1;",
    [SDB_STMT_DELETE_KEY_BACKUP] = "DELETE FROM key_backups WHERE user_id = ?1;",
};


// ===========================================================================
// Open / migrate
// ===========================================================================

ErrCode sdb_exec(ServerDb *db, const char *sql) {
    // Only ever called with the compile-time constant strings in this file.
    char *message = NULL;
    if (sqlite3_exec(db->handle, sql, NULL, NULL, &message) != SQLITE_OK) {
        LOG_ERROR("sqlite exec failed: %s", message != NULL ? message : "?");
        sqlite3_free(message);
        return ERR_DB;
    }
    return ERR_OK;
}

// One transaction per step so a crash cannot leave a half-migrated schema.
static ErrCode sdb_migrate_step(ServerDb *db, const char *sql) {
    ErrCode err = sdb_exec(db, "BEGIN;");
    if (err != ERR_OK) {
        return err;
    }
    err = sdb_exec(db, sql);
    if (err != ERR_OK) {
        sdb_exec(db, "ROLLBACK;");
        return err;
    }
    return sdb_exec(db, "COMMIT;");
}

static ErrCode sdb_migrate(ServerDb *db) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db->handle, "PRAGMA user_version;", -1, &stmt, NULL) != SQLITE_OK) {
        return ERR_DB;
    }
    int version = -1;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        version = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
    if (version < 0 || version > SDB_SCHEMA_VERSION) {
        LOG_ERROR("server database schema v%d is not supported (want <= v%d)", version,
                  SDB_SCHEMA_VERSION);
        return ERR_DB;
    }
    ErrCode err = ERR_OK;
    if (version < 1) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V1);
    }
    if (err == ERR_OK && version < 2) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V2);
    }
    if (err == ERR_OK && version < 3) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V3);
    }
    if (err == ERR_OK && version < 4) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V4);
    }
    if (err == ERR_OK && version < 5) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V5);
    }
    if (err == ERR_OK && version < 6) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V6);
    }
    if (err == ERR_OK && version < 7) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V7);
    }
    if (err == ERR_OK && version < 8) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V8);
    }
    if (err == ERR_OK && version < 9) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V9);
    }
    if (err == ERR_OK && version < 10) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V10);
    }
    if (err == ERR_OK && version < 11) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V11);
    }
    if (err == ERR_OK && version < 12) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V12);
    }
    if (err == ERR_OK && version < 13) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V13);
    }
    if (err == ERR_OK && version < 14) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V14);
    }
    if (err == ERR_OK && version < 15) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V15);
    }
    if (err == ERR_OK && version < 16) {
        err = sdb_migrate_step(db, SDB_SCHEMA_V16);
    }
    return err;
}

static ErrCode sdb_prepare_all(ServerDb *db) {
    for (size_t i = 0; i < SDB_STMT_COUNT; i++) {
        if (sqlite3_prepare_v2(db->handle, SDB_SQL[i], -1, &db->stmts[i], NULL) != SQLITE_OK) {
            LOG_ERROR("sqlite prepare failed: %s", sqlite3_errmsg(db->handle));
            return ERR_DB;
        }
    }
    return sdb_v16_prepare(db);  // Part 21 statements (server_db_v16.c).
}

ErrCode sdb_open(const char *path, ServerDb **out_db) {
    if (path == NULL || out_db == NULL) {
        return ERR_INVALID_ARG;
    }
    ServerDb *db = calloc(1, sizeof(*db));
    if (db == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_DB;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    if (sqlite3_open_v2(path, &db->handle, flags, NULL) == SQLITE_OK) {
        // The file holds token hashes: keep it private to the server's user.
        if (path[0] != ':') {
            plat_chmod_private_file(path);
        }
        err = sdb_exec(db, "PRAGMA journal_mode = WAL;");
    } else {
        LOG_ERROR("could not open server database: %s", sqlite3_errmsg(db->handle));
    }
    if (err == ERR_OK) {
        // busy_timeout: `clack_server --reset-code` may write while the hub
        // runs; either side waits briefly for the other's (tiny) write.
        err = sdb_exec(db, "PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON; PRAGMA busy_timeout = 1000;");
    }
    if (err == ERR_OK) {
        err = sdb_migrate(db);
    }
    if (err == ERR_OK) {
        err = sdb_prepare_all(db);
    }
    if (err != ERR_OK) {
        sdb_close(&db);
        return err;
    }
    *out_db = db;
    return ERR_OK;
}

void sdb_close(ServerDb **db) {
    if (db == NULL || *db == NULL) {
        return;
    }
    ServerDb *ctx = *db;
    for (size_t i = 0; i < SDB_STMT_COUNT; i++) {
        sqlite3_finalize(ctx->stmts[i]);  // NULL-safe.
    }
    sdb_v16_finalize(ctx);
    sqlite3_close(ctx->handle);
    free(ctx);
    *db = NULL;
}

// ===========================================================================
// Helpers
// ===========================================================================

sqlite3_stmt *sdb_stmt(ServerDb *db, SdbStmt which) {
    sqlite3_stmt *stmt = db->stmts[which];
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return stmt;
}

StrSlice sdb_column_text(sqlite3_stmt *stmt, int column) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    int bytes = sqlite3_column_bytes(stmt, column);
    if (text == NULL || bytes < 0) {
        return str_make("", 0);
    }
    return str_make((const char *)text, (size_t)bytes);
}

uint64_t sdb_column_id(sqlite3_stmt *stmt, int column) {
    sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    return (value > 0) ? (uint64_t)value : 0u;
}

bool sdb_id_fits(uint64_t id) {
    return id <= (uint64_t)INT64_MAX;
}

bool sdb_text_fits(StrSlice s) {
    return s.len <= (size_t)INT32_MAX;
}

// Runs a write statement whose parameters are already bound.
ErrCode sdb_step_write(ServerDb *db, sqlite3_stmt *stmt, int bind_rc, uint64_t *out_id) {
    int rc = (bind_rc == SQLITE_OK) ? sqlite3_step(stmt) : bind_rc;
    sqlite3_reset(stmt);
    if (rc != SQLITE_DONE) {
        LOG_ERROR("server db write failed: %s", sqlite3_errmsg(db->handle));
        return (rc == SQLITE_CONSTRAINT) ? ERR_ALREADY_EXISTS : ERR_DB;
    }
    if (out_id != NULL) {
        *out_id = (uint64_t)sqlite3_last_insert_rowid(db->handle);
    }
    return ERR_OK;
}

// ===========================================================================
// Loads (startup only)
// ===========================================================================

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
        sdb_read_user_profile(stmt, &user);  // Columns 3..11 (server_db_account.c).
        visit(&user, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_load_channels(ServerDb *db, SdbChannelVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_CHANNELS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbChannel channel = {.id = sdb_column_id(stmt, 0), .name = sdb_column_text(stmt, 1),
                              .dm_user_ids = {sdb_column_id(stmt, 2), sdb_column_id(stmt, 3)},
                              .creator_id = sdb_column_id(stmt, 4)};
        sdb_read_channel_v15(stmt, &channel);  // Columns 5..12.
        visit(&channel, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_load_members(ServerDb *db, SdbMemberVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_MEMBERS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        visit(sdb_column_id(stmt, 0), sdb_column_id(stmt, 1), userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

// ===========================================================================
// Writes
// ===========================================================================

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

ErrCode sdb_insert_channel(ServerDb *db, StrSlice name, uint64_t creator_id, uint8_t visibility, int64_t now_ms,
                           uint64_t *out_id) {
    if (db == NULL || out_id == NULL || !sdb_text_fits(name) || !sdb_id_fits(creator_id) || visibility > 1u) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_CHANNEL);
    int rc = sqlite3_bind_text(stmt, 1, name.ptr, (int)name.len, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = (creator_id == 0) ? sqlite3_bind_null(stmt, 2)
                               : sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, 4, (int)visibility);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

static ErrCode sdb_insert_dm_row(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, int64_t now_ms,
                                 uint64_t *out_id) {
    char name[64];
    int n = snprintf(name, sizeof(name), "@dm-%llu-%llu", (unsigned long long)lo, (unsigned long long)hi);
    if (n <= 0 || (size_t)n >= sizeof(name)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_DM_CHANNEL);
    int rc = sqlite3_bind_text(stmt, 1, name, n, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)creator_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 4, (sqlite3_int64)lo);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 5, (sqlite3_int64)hi);
    }
    return sdb_step_write(db, stmt, rc, out_id);
}

// One transaction: a DM never exists without both of its members.
ErrCode sdb_insert_dm_channel(ServerDb *db, uint64_t lo, uint64_t hi, uint64_t creator_id, int64_t now_ms,
                              uint64_t *out_id) {
    if (db == NULL || out_id == NULL || lo == 0 || lo > hi || !sdb_id_fits(hi) || !sdb_id_fits(creator_id)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = sdb_exec(db, "BEGIN;");
    if (err != ERR_OK) {
        return err;
    }
    uint64_t id = 0;
    err = sdb_insert_dm_row(db, lo, hi, creator_id, now_ms, &id);
    if (err == ERR_OK) {
        err = sdb_insert_member(db, id, lo, now_ms);
    }
    if (err == ERR_OK && hi != lo) {
        err = sdb_insert_member(db, id, hi, now_ms);
    }
    if (err != ERR_OK) {
        sdb_exec(db, "ROLLBACK;");
        return err;
    }
    err = sdb_exec(db, "COMMIT;");
    if (err == ERR_OK) {
        *out_id = id;
    }
    return err;
}

ErrCode sdb_insert_member(ServerDb *db, uint64_t channel_id, uint64_t user_id, int64_t now_ms) {
    if (db == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_MEMBER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

static int sdb_bind_sha_user(sqlite3_stmt *stmt, const uint8_t sha256[ATTACH_SHA256_BYTES],
                             uint64_t user_id) {
    int rc = sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)user_id);
    }
    return rc;
}

ErrCode sdb_record_blob(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t size,
                        uint64_t owner_id, int64_t now_ms) {
    if (db == NULL || sha256 == NULL || size == 0 || size > ATTACH_MAX_BYTES ||
        !sdb_id_fits(owner_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_BLOB);
    int rc = sqlite3_bind_blob(stmt, 1, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)size);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, now_ms);
    }
    ErrCode err = sdb_step_write(db, stmt, rc, NULL);
    if (err != ERR_OK) {
        return err;
    }
    stmt = sdb_stmt(db, SDB_STMT_INSERT_BLOB_OWNER);
    return sdb_step_write(db, stmt, sdb_bind_sha_user(stmt, sha256, owner_id), NULL);
}

// Runs a single-row query bound to (sha, user); *out_found says if a row came back.
static ErrCode sdb_query_sha_user(ServerDb *db, SdbStmt which, const uint8_t *sha256,
                                  uint64_t user_id, bool *out_found, int64_t *out_value) {
    if (db == NULL || sha256 == NULL || out_found == NULL || !sdb_id_fits(user_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, which);
    if (sdb_bind_sha_user(stmt, sha256, user_id) != SQLITE_OK) {
        return ERR_DB;
    }
    int rc = sqlite3_step(stmt);
    *out_found = (rc == SQLITE_ROW);
    if (*out_found && out_value != NULL) {
        *out_value = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW || rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode sdb_blob_owned(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                       bool *out_owned, uint64_t *out_size) {
    int64_t size = 0;
    ErrCode err = sdb_query_sha_user(db, SDB_STMT_BLOB_OWNED, sha256, user_id, out_owned, &size);
    if (err == ERR_OK && out_size != NULL) {
        *out_size = (size > 0) ? (uint64_t)size : 0u;
    }
    return err;
}

ErrCode sdb_blob_visible(ServerDb *db, const uint8_t sha256[ATTACH_SHA256_BYTES], uint64_t user_id,
                         bool *out_visible) {
    return sdb_query_sha_user(db, SDB_STMT_BLOB_VISIBLE, sha256, user_id, out_visible, NULL);
}

// ===========================================================================
// Reads
// ===========================================================================

static uint64_t sdb_column_u64(sqlite3_stmt *stmt, int column) {
    sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    return (value > 0) ? (uint64_t)value : 0u;
}

// Reads the 7 attachment columns starting at `first`. Rows from disk are
// untrusted: anything out of range means "no attachment" (and the row is
// then skipped by the sync visitor if it has no text either).
static bool sdb_read_attachment(sqlite3_stmt *stmt, int first, Attachment *out) {
    const void *sha = sqlite3_column_blob(stmt, first);
    if (sha == NULL || sqlite3_column_bytes(stmt, first) != (int)ATTACH_SHA256_BYTES) {
        return false;
    }
    Attachment att = {0};
    memcpy(att.sha256, sha, ATTACH_SHA256_BYTES);
    att.size = sdb_column_u64(stmt, first + 1);
    uint64_t kind = sdb_column_u64(stmt, first + 2);
    uint64_t width = sdb_column_u64(stmt, first + 3);
    uint64_t height = sdb_column_u64(stmt, first + 4);
    uint64_t duration = sdb_column_u64(stmt, first + 5);
    if (kind > ATTACH_KIND_VIDEO || width > ATTACH_MAX_DIMENSION || height > ATTACH_MAX_DIMENSION ||
        duration > ATTACH_MAX_DURATION_MS) {
        return false;
    }
    att.kind = (AttachKind)kind;
    att.width = (uint16_t)width;
    att.height = (uint16_t)height;
    att.duration_ms = (uint32_t)duration;
    if (!attachment_set_name(&att, sdb_column_text(stmt, first + 6)) || !attachment_is_valid(&att)) {
        return false;
    }
    *out = att;
    return true;
}

ErrCode sdb_visit_messages_after(ServerDb *db, uint64_t channel_id, uint64_t after_id,
                                 uint32_t limit, SdbMessageVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || !sdb_id_fits(channel_id) || !sdb_id_fits(after_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MESSAGES_AFTER);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 2, (sqlite3_int64)after_id);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit);
    }
    if (rc != SQLITE_OK) {
        return ERR_DB;
    }
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SdbMessage msg = {
            .id = sdb_column_id(stmt, 0),
            .channel_id = channel_id,
            .author_id = sdb_column_id(stmt, 1),
            .body = sdb_column_text(stmt, 2),
            .sent_at_ms = sqlite3_column_int64(stmt, 3),
        };
        msg.has_attachment = sdb_read_attachment(stmt, 4, &msg.attachment);
        if (!visit(&msg, userdata)) {
            rc = SQLITE_DONE;
            break;
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

// ===========================================================================
// Emotes and reactions (Part 4)
// ===========================================================================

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

// ===========================================================================
// Segment log support (Part 8)
// ===========================================================================

ErrCode sdb_record_channel_blob(ServerDb *db, uint64_t channel_id,
                                const uint8_t sha256[ATTACH_SHA256_BYTES]) {
    if (db == NULL || sha256 == NULL || !sdb_id_fits(channel_id)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_INSERT_CHANNEL_BLOB);
    int rc = sqlite3_bind_int64(stmt, 1, (sqlite3_int64)channel_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    }
    return sdb_step_write(db, stmt, rc, NULL);
}

ErrCode sdb_max_message_id(ServerDb *db, uint64_t *out_id) {
    if (db == NULL || out_id == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_MAX_MESSAGE_ID);
    int rc = sqlite3_step(stmt);
    *out_id = (rc == SQLITE_ROW) ? sdb_column_u64(stmt, 0) : 0u;
    sqlite3_reset(stmt);
    return (rc == SQLITE_ROW) ? ERR_OK : ERR_DB;
}

ErrCode sdb_load_user_blob_bytes(ServerDb *db, SdbUserBytesVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = sdb_stmt(db, SDB_STMT_LOAD_USER_BLOB_BYTES);
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        uint64_t user_id = sdb_column_id(stmt, 0);
        uint64_t total_bytes = sdb_column_u64(stmt, 1);
        if (user_id != 0) {
            visit(user_id, total_bytes, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}
