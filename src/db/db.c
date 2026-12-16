#include "db/db.h"
#include "db/db_internal.h"

#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "core/emoji_data.h"
#include "core/log.h"

// Bump DB_SCHEMA_VERSION and add a migration step when the schema changes;
// never edit an already-shipped step.
#define DB_SCHEMA_VERSION 13

// v1 (Part 1): one peer-to-peer history table.
static const char *const DB_SCHEMA_V1 =
    "CREATE TABLE IF NOT EXISTS messages ("
    "  id             INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  is_outgoing    INTEGER NOT NULL CHECK (is_outgoing IN (0, 1)),"
    "  author         TEXT    NOT NULL,"
    "  body           TEXT    NOT NULL,"
    "  sent_at_ms     INTEGER NOT NULL,"
    "  received_at_ms INTEGER NOT NULL"
    ");"
    "PRAGMA user_version = 1;";

// v2 (Part 2): a cache of one hub account. Part 1 history is kept, renamed,
// rather than deleted. Ids are the hub's ids, so INSERT OR IGNORE on the
// primary key is what de-duplicates backfilled messages.
static const char *const DB_SCHEMA_V2 =
    "ALTER TABLE messages RENAME TO p2p_messages_v1;"
    "CREATE TABLE users ("
    "  id   INTEGER PRIMARY KEY,"
    "  name TEXT NOT NULL"
    ");"
    "CREATE TABLE channels ("
    "  id                   INTEGER PRIMARY KEY,"
    "  name                 TEXT    NOT NULL,"
    "  last_read_message_id INTEGER NOT NULL DEFAULT 0"
    ");"
    "CREATE TABLE channel_members ("
    "  channel_id INTEGER NOT NULL,"
    "  user_id    INTEGER NOT NULL,"
    "  PRIMARY KEY (channel_id, user_id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE messages ("
    "  id             INTEGER PRIMARY KEY,"
    "  channel_id     INTEGER NOT NULL,"
    "  author_id      INTEGER NOT NULL,"
    "  body           TEXT    NOT NULL,"
    "  sent_at_ms     INTEGER NOT NULL,"
    "  received_at_ms INTEGER NOT NULL"
    ");"
    "CREATE INDEX messages_by_channel ON messages(channel_id, id);"
    "CREATE TABLE session ("
    "  id        INTEGER PRIMARY KEY CHECK (id = 1),"
    "  server    TEXT    NOT NULL,"
    "  user_name TEXT    NOT NULL,"
    "  user_id   INTEGER NOT NULL,"
    "  token     BLOB"
    ");"
    "PRAGMA user_version = 2;";

// v3 (Part 3): messages may carry one attachment (metadata only; the bytes
// live in the media cache directory under their SHA-256).
static const char *const DB_SCHEMA_V3 =
    "ALTER TABLE messages ADD COLUMN att_sha BLOB;"
    "ALTER TABLE messages ADD COLUMN att_size INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_kind INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_width INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_height INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_duration_ms INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_name TEXT;"
    "PRAGMA user_version = 3;";

// v4 (Part 4): custom emotes and the latest state of every reaction
// (message, user, name) with the hub's sequence number. Removed reactions
// stay as is_active = 0 rows so an older copy can never resurrect them.
static const char *const DB_SCHEMA_V4 =
    "CREATE TABLE emotes ("
    "  id         INTEGER PRIMARY KEY,"
    "  name       TEXT    NOT NULL,"
    "  sha        BLOB    NOT NULL,"
    "  size       INTEGER NOT NULL,"
    "  creator_id INTEGER NOT NULL"
    ");"
    "CREATE TABLE reactions ("
    "  message_id INTEGER NOT NULL,"
    "  user_id    INTEGER NOT NULL,"
    "  name       TEXT    NOT NULL,"
    "  channel_id INTEGER NOT NULL,"
    "  is_active  INTEGER NOT NULL,"
    "  seq        INTEGER NOT NULL,"
    "  PRIMARY KEY (message_id, user_id, name)"
    ") WITHOUT ROWID;"
    "CREATE INDEX reactions_by_channel ON reactions(channel_id, message_id);"
    "CREATE INDEX reactions_by_seq ON reactions(channel_id, seq);"
    "PRAGMA user_version = 4;";

// v5 (Part 5): profiles (with the hub's revision, so a stale update never
// overwrites a newer one), and the hub identity pinned on first contact.
// session.token is only read now (a pre-v5 token, cleared once claimed).
static const char *const DB_SCHEMA_V5 =
    "ALTER TABLE users ADD COLUMN profile_rev INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE users ADD COLUMN display_name TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE users ADD COLUMN status TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE users ADD COLUMN bio TEXT NOT NULL DEFAULT '';"
    "ALTER TABLE users ADD COLUMN avatar_small_sha BLOB;"
    "ALTER TABLE users ADD COLUMN avatar_small_size INTEGER;"
    "ALTER TABLE users ADD COLUMN avatar_large_sha BLOB;"
    "ALTER TABLE users ADD COLUMN avatar_large_size INTEGER;"
    "ALTER TABLE session ADD COLUMN hub_identity BLOB;"
    "PRAGMA user_version = 5;";

// v6 (protocol v6): direct messages. dm_peer_id is the other person (our
// own id for notes to self); 0 for a #channel. A DM row has an empty name:
// the sidebar shows the peer's name, which can change.
static const char *const DB_SCHEMA_V6 =
    "ALTER TABLE channels ADD COLUMN dm_peer_id INTEGER NOT NULL DEFAULT 0;"
    "PRAGMA user_version = 6;";

// v7 (Part 9): E2EE peer public key bundles + TOFU pin state, Argon2id-sealed
// device identity backup in session, and encrypted DM attachment metadata.
static const char *const DB_SCHEMA_V7 =
    "ALTER TABLE users ADD COLUMN e2ee_ed25519_pk BLOB;"
    "ALTER TABLE users ADD COLUMN e2ee_x25519_pk BLOB;"
    "ALTER TABLE users ADD COLUMN e2ee_sig BLOB;"
    "ALTER TABLE users ADD COLUMN e2ee_pinned_ed25519_pk BLOB;"
    "ALTER TABLE users ADD COLUMN e2ee_key_changed INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE session ADD COLUMN e2ee_sealed_identity BLOB;"
    "ALTER TABLE messages ADD COLUMN att_cipher_sha BLOB;"
    "ALTER TABLE messages ADD COLUMN att_cipher_size INTEGER;"
    "ALTER TABLE messages ADD COLUMN att_file_key BLOB;"
    "ALTER TABLE messages ADD COLUMN att_file_header BLOB;"
    "PRAGMA user_version = 7;";

// v8 (Part 10): a full-text index over decrypted message bodies, so search
// never leaves this computer, and the group (Sender Keys) receiver chains.
// The index is external-content (bodies are not stored twice), kept in step
// by triggers and rebuilt once here for existing history. Both tables live in
// the encrypted file: see documentation/sender_keys.md.
static const char *const DB_SCHEMA_V8 =
    "CREATE VIRTUAL TABLE messages_fts USING fts5("
    "  body, content = 'messages', content_rowid = 'id',"
    "  tokenize = 'unicode61 remove_diacritics 2', prefix = '2 3');"
    "CREATE TRIGGER messages_fts_insert AFTER INSERT ON messages BEGIN"
    "  INSERT INTO messages_fts (rowid, body) VALUES (new.id, new.body);"
    "END;"
    "CREATE TRIGGER messages_fts_delete AFTER DELETE ON messages BEGIN"
    "  INSERT INTO messages_fts (messages_fts, rowid, body) VALUES ('delete', old.id, old.body);"
    "END;"
    "CREATE TRIGGER messages_fts_update AFTER UPDATE OF body ON messages BEGIN"
    "  INSERT INTO messages_fts (messages_fts, rowid, body) VALUES ('delete', old.id, old.body);"
    "  INSERT INTO messages_fts (rowid, body) VALUES (new.id, new.body);"
    "END;"
    "INSERT INTO messages_fts (messages_fts) VALUES ('rebuild');"
    "CREATE TABLE sender_keys ("
    "  channel_id      INTEGER NOT NULL,"
    "  sender_id       INTEGER NOT NULL,"
    "  epoch           INTEGER NOT NULL CHECK (epoch > 0),"
    "  iteration       INTEGER NOT NULL CHECK (iteration >= 0),"
    "  chain_key       BLOB    NOT NULL CHECK (length(chain_key) = 32),"
    "  installed_at_ms INTEGER NOT NULL,"
    "  PRIMARY KEY (channel_id, sender_id, epoch)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 8;";

// v9 (Part 12): threads, edit/delete metadata, persistent per-channel/per-thread
// drafts, thread follows, and persistent offline compose queue (pending_outbox).
static const char *const DB_SCHEMA_V9 =
    "ALTER TABLE messages ADD COLUMN parent_id INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE messages ADD COLUMN broadcast_to_channel INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE messages ADD COLUMN reply_count INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE messages ADD COLUMN last_reply_at_ms INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE messages ADD COLUMN edited_at_ms INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE messages ADD COLUMN is_deleted INTEGER NOT NULL DEFAULT 0;"
    "CREATE INDEX messages_by_parent ON messages(channel_id, parent_id, id);"
    "CREATE TABLE drafts ("
    "  channel_id    INTEGER NOT NULL,"
    "  parent_id     INTEGER NOT NULL DEFAULT 0,"
    "  body          TEXT    NOT NULL,"
    "  updated_at_ms INTEGER NOT NULL,"
    "  PRIMARY KEY (channel_id, parent_id)"
    ") WITHOUT ROWID;"
    "CREATE TABLE pending_outbox ("
    "  id                   INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  channel_id           INTEGER NOT NULL,"
    "  parent_id            INTEGER NOT NULL DEFAULT 0,"
    "  broadcast_to_channel INTEGER NOT NULL DEFAULT 0,"
    "  msg_kind             INTEGER NOT NULL DEFAULT 0,"
    "  target_message_id    INTEGER NOT NULL DEFAULT 0,"
    "  client_nonce         INTEGER NOT NULL,"
    "  body                 TEXT    NOT NULL,"
    "  created_at_ms        INTEGER NOT NULL"
    ");"
    "CREATE TABLE thread_follows ("
    "  channel_id INTEGER NOT NULL,"
    "  parent_id  INTEGER NOT NULL,"
    "  PRIMARY KEY (channel_id, parent_id)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 9;";

// v10 (Part 14A): pinned messages mirrored from the hub (rebuilt on every
// bootstrap, so the hub stays the source of truth).
static const char *const DB_SCHEMA_V10 =
    "CREATE TABLE pins ("
    "  channel_id   INTEGER NOT NULL,"
    "  message_id   INTEGER NOT NULL,"
    "  pinned_by    INTEGER NOT NULL,"
    "  pinned_at_ms INTEGER NOT NULL,"
    "  PRIMARY KEY (channel_id, message_id)"
    ") WITHOUT ROWID;"
    "PRAGMA user_version = 10;";

// v11 (Part 14B): saved items ("Later"), reminders, local previews for
// scheduled E2EE messages, and personal sync version counter.
static const char *const DB_SCHEMA_V11 =
    "CREATE TABLE bookmarks ("
    "  message_id  INTEGER PRIMARY KEY,"
    "  channel_id  INTEGER NOT NULL,"
    "  author_id   INTEGER NOT NULL,"
    "  saved_at_ms INTEGER NOT NULL,"
    "  due_at_ms   INTEGER NOT NULL DEFAULT 0,"
    "  status      INTEGER NOT NULL DEFAULT 0,"
    "  preview     TEXT    NOT NULL DEFAULT ''"
    ");"
    "CREATE TABLE reminders ("
    "  id            INTEGER PRIMARY KEY,"
    "  channel_id    INTEGER NOT NULL DEFAULT 0,"
    "  message_id    INTEGER NOT NULL DEFAULT 0,"
    "  remind_at_ms  INTEGER NOT NULL,"
    "  created_at_ms INTEGER NOT NULL,"
    "  state         INTEGER NOT NULL DEFAULT 0,"
    "  text          TEXT    NOT NULL DEFAULT ''"
    ");"
    "CREATE TABLE scheduled_drafts ("
    "  scheduled_id  INTEGER PRIMARY KEY,"
    "  channel_id    INTEGER NOT NULL,"
    "  deliver_at_ms INTEGER NOT NULL,"
    "  body          TEXT    NOT NULL DEFAULT ''"
    ");"
    "CREATE TABLE personal_sync_meta ("
    "  id      INTEGER PRIMARY KEY CHECK (id = 1),"
    "  version INTEGER NOT NULL DEFAULT 0"
    ");"
    "PRAGMA user_version = 11;";

// v12 (Part 15): per-channel notification settings and the Activity feed
// (mentions, keyword alerts and replies). Both are local only: the hub never
// learns who was mentioned or what a person muted.
static const char *const DB_SCHEMA_V12 =
    "CREATE TABLE channel_prefs ("
    "  channel_id   INTEGER PRIMARY KEY,"
    "  notify_level INTEGER NOT NULL DEFAULT 0,"
    "  is_muted     INTEGER NOT NULL DEFAULT 0"
    ");"
    "CREATE TABLE activity ("
    "  message_id INTEGER PRIMARY KEY,"
    "  channel_id INTEGER NOT NULL,"
    "  author_id  INTEGER NOT NULL,"
    "  kind       INTEGER NOT NULL,"
    "  at_ms      INTEGER NOT NULL,"
    "  is_read    INTEGER NOT NULL DEFAULT 0,"
    "  preview    TEXT    NOT NULL DEFAULT ''"
    ");"
    "CREATE INDEX activity_by_time ON activity (at_ms DESC);"
    "PRAGMA user_version = 12;";

// v13 (Part 20): persist Group DMs (channels.kind = 2) in local encrypted SQLite
// so they appear immediately on launch without waiting for hub re-announcement.
static const char *const DB_SCHEMA_V13 =
    "ALTER TABLE channels ADD COLUMN kind INTEGER NOT NULL DEFAULT 0;"
    "UPDATE channels SET kind = 1 WHERE dm_peer_id != 0;"
    "PRAGMA user_version = 13;";


#define DB_MESSAGE_SELECT_COLS \
    "SELECT m.id, m.author_id, COALESCE(u.name, ''), m.body, m.sent_at_ms, m.att_sha," \
    " m.att_size, m.att_kind, m.att_width, m.att_height, m.att_duration_ms, m.att_name," \
    " m.att_cipher_sha, m.att_cipher_size, m.att_file_key, m.att_file_header," \
    " m.parent_id, m.broadcast_to_channel, m.reply_count, m.last_reply_at_ms," \
    " m.edited_at_ms, m.is_deleted, m.channel_id " \
    "FROM messages m LEFT JOIN users u ON u.id = m.author_id "

#define DB_PAGE_COLUMNS \
    DB_MESSAGE_SELECT_COLS "WHERE m.channel_id = ?1 AND (m.parent_id = 0 OR m.broadcast_to_channel = 1) "

const char *const DB_SQL[DB_STMT_COUNT] = {
    [DB_STMT_UPSERT_USER] = "INSERT INTO users (id, name) VALUES (?1, ?2) "
                            "ON CONFLICT(id) DO UPDATE SET name = excluded.name;",
    [DB_STMT_UPSERT_CHANNEL] = "INSERT INTO channels (id, name, kind) VALUES (?1, ?2, 0) "
                               "ON CONFLICT(id) DO UPDATE SET name = excluded.name, kind = 0;",
    [DB_STMT_UPSERT_DM] = "INSERT INTO channels (id, name, dm_peer_id, kind) VALUES (?1, '', ?2, 1) "
                          "ON CONFLICT(id) DO UPDATE SET name = '', dm_peer_id = excluded.dm_peer_id, kind = 1;",
    [DB_STMT_UPSERT_GROUP_DM] = "INSERT INTO channels (id, name, dm_peer_id, kind) VALUES (?1, '', 0, 2) "
                                "ON CONFLICT(id) DO UPDATE SET name = '', dm_peer_id = 0, kind = 2;",
    [DB_STMT_INSERT_MEMBER] =
        "INSERT OR IGNORE INTO channel_members (channel_id, user_id) VALUES (?1, ?2);",
    [DB_STMT_INSERT_MESSAGE] =
        "INSERT OR IGNORE INTO messages "
        "(id, channel_id, author_id, body, sent_at_ms, received_at_ms, att_sha, att_size,"
        " att_kind, att_width, att_height, att_duration_ms, att_name,"
        " att_cipher_sha, att_cipher_size, att_file_key, att_file_header,"
        " parent_id, broadcast_to_channel, edited_at_ms, is_deleted) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17,"
        "        ?18, ?19, ?20, ?21);",
    [DB_STMT_SET_LAST_READ] = "UPDATE channels SET last_read_message_id = ?2 "
                              "WHERE id = ?1 AND last_read_message_id < ?2;",
    // Part 14A: "Mark unread" and cursors synced from our other devices may
    // move the cursor backward, so this one sets it exactly.
    [DB_STMT_SET_READ_CURSOR] = "UPDATE channels SET last_read_message_id = ?2 WHERE id = ?1;",
    [DB_STMT_COUNT_UNREAD] =
        "SELECT COUNT(*) FROM messages WHERE channel_id = ?1 AND id > ?2 AND author_id != ?3;",
    [DB_STMT_UPSERT_PIN] =
        "INSERT INTO pins (channel_id, message_id, pinned_by, pinned_at_ms) VALUES (?1, ?2, ?3, ?4)"
        " ON CONFLICT (channel_id, message_id) DO UPDATE SET pinned_by = excluded.pinned_by,"
        " pinned_at_ms = excluded.pinned_at_ms;",
    [DB_STMT_DELETE_PIN] = "DELETE FROM pins WHERE channel_id = ?1 AND message_id = ?2;",
    [DB_STMT_CLEAR_PINS] = "DELETE FROM pins;",
    [DB_STMT_LOAD_PINS] = "SELECT channel_id, message_id, pinned_by, pinned_at_ms FROM pins;",
    [DB_STMT_LOAD_PINNED_MESSAGES] =
        DB_MESSAGE_SELECT_COLS
        "JOIN pins p ON p.channel_id = m.channel_id AND p.message_id = m.id "
        "WHERE m.channel_id = ?1 ORDER BY p.pinned_at_ms DESC, m.id DESC LIMIT ?2;",
    [DB_STMT_LOAD_USERS] =
        "SELECT id, name, profile_rev, display_name, status, bio, avatar_small_sha, avatar_small_size,"
        " avatar_large_sha, avatar_large_size, e2ee_ed25519_pk, e2ee_x25519_pk, e2ee_sig,"
        " e2ee_pinned_ed25519_pk, e2ee_key_changed FROM users ORDER BY id;",
    [DB_STMT_LOAD_CHANNELS] =
        "SELECT c.id, c.name, c.last_read_message_id,"
        "  COALESCE((SELECT MAX(m.id) FROM messages m WHERE m.channel_id = c.id), 0),"
        "  (SELECT COUNT(*) FROM messages m WHERE m.channel_id = c.id"
        "     AND m.id > c.last_read_message_id AND m.author_id != ?1),"
        "  COALESCE((SELECT MAX(r.seq) FROM reactions r WHERE r.channel_id = c.id), 0),"
        "  c.dm_peer_id,"
        "  c.kind "
        "FROM channels c ORDER BY c.name;",
    [DB_STMT_LOAD_MEMBERS] = "SELECT channel_id, user_id FROM channel_members;",
    // Newest-first subqueries, re-sorted so callers always see ascending ids.
    [DB_STMT_PAGE_LATEST] = "SELECT * FROM (" DB_PAGE_COLUMNS
                            "AND ?2 >= 0 ORDER BY m.id DESC LIMIT ?3) ORDER BY 1 ASC;",
    [DB_STMT_PAGE_BEFORE] = "SELECT * FROM (" DB_PAGE_COLUMNS
                            "AND m.id < ?2 ORDER BY m.id DESC LIMIT ?3) ORDER BY 1 ASC;",
    [DB_STMT_PAGE_AFTER] = DB_PAGE_COLUMNS "AND m.id > ?2 ORDER BY m.id ASC LIMIT ?3;",
    [DB_STMT_LOAD_SESSION] =
        "SELECT server, user_name, user_id, token, hub_identity, e2ee_sealed_identity FROM session WHERE id = 1;",
    [DB_STMT_SAVE_SESSION] =
        "INSERT INTO session (id, server, user_name, user_id, token, hub_identity, e2ee_sealed_identity) "
        "VALUES (1, ?1, ?2, ?3, ?4, ?5, ?6) "
        "ON CONFLICT(id) DO UPDATE SET server = excluded.server, user_name = excluded.user_name,"
        "  user_id = excluded.user_id, token = excluded.token,"
        "  hub_identity = COALESCE(excluded.hub_identity, session.hub_identity),"
        "  e2ee_sealed_identity = COALESCE(excluded.e2ee_sealed_identity, session.e2ee_sealed_identity);",
    [DB_STMT_UPSERT_EMOTE] =
        "INSERT INTO emotes (id, name, sha, size, creator_id) VALUES (?1, ?2, ?3, ?4, ?5) "
        "ON CONFLICT(id) DO UPDATE SET name = excluded.name, sha = excluded.sha, size = excluded.size,"
        "  creator_id = excluded.creator_id;",
    [DB_STMT_DELETE_EMOTE] = "DELETE FROM emotes WHERE id = ?1;",
    [DB_STMT_LOAD_EMOTES] = "SELECT id, name, sha, size, creator_id FROM emotes ORDER BY id;",
    [DB_STMT_APPLY_REACTION] =
        "INSERT INTO reactions (message_id, user_id, name, channel_id, is_active, seq) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6) "
        "ON CONFLICT (message_id, user_id, name) DO UPDATE SET is_active = excluded.is_active,"
        "  seq = excluded.seq WHERE excluded.seq > reactions.seq;",
    [DB_STMT_LOAD_REACTIONS] =
        "SELECT message_id, name, COUNT(*), MAX(user_id = ?4) FROM reactions "
        "WHERE channel_id = ?1 AND message_id BETWEEN ?2 AND ?3 AND is_active = 1 "
        "GROUP BY message_id, name ORDER BY message_id, MIN(seq);",
    [DB_STMT_SET_PROFILE] =
        "UPDATE users SET profile_rev = ?2, display_name = ?3, status = ?4, bio = ?5,"
        " avatar_small_sha = ?6, avatar_small_size = ?7, avatar_large_sha = ?8, avatar_large_size = ?9 "
        "WHERE id = ?1 AND profile_rev < ?2;",
    [DB_STMT_FORGET_IDENTITY] = "UPDATE session SET hub_identity = NULL WHERE id = 1;",
    [DB_STMT_SET_PEER_IDENTITY] =
        "UPDATE users SET e2ee_ed25519_pk = ?2, e2ee_x25519_pk = ?3, e2ee_sig = ?4,"
        " e2ee_pinned_ed25519_pk = ?5, e2ee_key_changed = ?6 WHERE id = ?1;",
    // Part 10. Search walks the FTS index newest-first and stops at the
    // limit, so a common word costs the same as a rare one.
    [DB_STMT_SEARCH] =
        "SELECT m.id, m.channel_id, m.author_id, COALESCE(u.name, ''), m.body, m.sent_at_ms "
        "FROM (SELECT rowid AS rid FROM messages_fts WHERE messages_fts MATCH ?1"
        "      ORDER BY rowid DESC LIMIT ?2) hit "
        "JOIN messages m ON m.id = hit.rid LEFT JOIN users u ON u.id = m.author_id "
        "WHERE m.is_deleted = 0 "
        "ORDER BY m.id DESC;",
    [DB_STMT_DELETE_MEMBER] = "DELETE FROM channel_members WHERE channel_id = ?1 AND user_id = ?2;",
    [DB_STMT_DELETE_CHANNEL_REACTIONS] = "DELETE FROM reactions WHERE channel_id = ?1;",
    [DB_STMT_DELETE_CHANNEL_MESSAGES] = "DELETE FROM messages WHERE channel_id = ?1;",
    [DB_STMT_DELETE_CHANNEL_MEMBERS] = "DELETE FROM channel_members WHERE channel_id = ?1;",
    [DB_STMT_DELETE_CHANNEL_SENDER_KEYS] = "DELETE FROM sender_keys WHERE channel_id = ?1;",
    [DB_STMT_DELETE_CHANNEL] = "DELETE FROM channels WHERE id = ?1;",
    // A chain only moves forward: an older copy never overwrites a newer one.
    [DB_STMT_SAVE_SENDER_KEY] =
        "INSERT INTO sender_keys (channel_id, sender_id, epoch, iteration, chain_key, installed_at_ms) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6) "
        "ON CONFLICT (channel_id, sender_id, epoch) DO UPDATE SET iteration = excluded.iteration,"
        "  chain_key = excluded.chain_key WHERE excluded.iteration >= sender_keys.iteration;",
    [DB_STMT_PRUNE_SENDER_KEYS] =
        "DELETE FROM sender_keys WHERE channel_id = ?1 AND sender_id = ?2 AND epoch NOT IN ("
        "  SELECT epoch FROM sender_keys WHERE channel_id = ?1 AND sender_id = ?2"
        "  ORDER BY installed_at_ms DESC, epoch DESC LIMIT ?3);",
    [DB_STMT_LOAD_SENDER_KEYS] =
        "SELECT channel_id, sender_id, epoch, iteration, chain_key, installed_at_ms FROM sender_keys "
        "ORDER BY installed_at_ms ASC, epoch ASC;",
    [DB_STMT_DELETE_SENDER_KEYS] = "DELETE FROM sender_keys WHERE channel_id = ?1 AND sender_id = ?2;",
    // Part 12: threads, edit/delete, drafts, and offline outbox.
    [DB_STMT_BUMP_PARENT_REPLY] =
        "UPDATE messages SET reply_count = reply_count + 1,"
        " last_reply_at_ms = CASE WHEN ?2 > last_reply_at_ms THEN ?2 ELSE last_reply_at_ms END "
        "WHERE id = ?1;",
    [DB_STMT_DEC_PARENT_REPLY] =
        "UPDATE messages SET reply_count = CASE WHEN reply_count > 0 THEN reply_count - 1 ELSE 0 END "
        "WHERE id = ?1;",
    [DB_STMT_EDIT_MESSAGE] =
        "UPDATE messages SET body = ?3, edited_at_ms = ?4 "
        "WHERE id = ?1 AND author_id = ?2 AND is_deleted = 0;",
    [DB_STMT_DELETE_MESSAGE] =
        "UPDATE messages SET body = '', is_deleted = 1, att_sha = NULL, att_size = NULL,"
        " att_kind = NULL, att_width = NULL, att_height = NULL, att_duration_ms = NULL,"
        " att_name = NULL, att_cipher_sha = NULL, att_cipher_size = NULL,"
        " att_file_key = NULL, att_file_header = NULL "
        "WHERE id = ?1 AND author_id = ?2;",
    [DB_STMT_GET_MESSAGE_INFO] =
        "SELECT author_id, parent_id, is_deleted FROM messages WHERE id = ?1;",
    [DB_STMT_LOAD_THREAD_REPLIES] =
        DB_MESSAGE_SELECT_COLS
        "WHERE m.channel_id = ?1 AND (m.id = ?2 OR m.parent_id = ?2) ORDER BY m.id ASC LIMIT ?3;",
    [DB_STMT_LOAD_THREADS] =
        DB_MESSAGE_SELECT_COLS
        "WHERE m.parent_id = 0 AND m.reply_count > 0 AND ("
        "  m.author_id = ?1 OR"
        "  EXISTS (SELECT 1 FROM messages r WHERE r.parent_id = m.id AND r.author_id = ?1) OR"
        "  EXISTS (SELECT 1 FROM thread_follows f WHERE f.channel_id = m.channel_id AND f.parent_id = m.id)"
        ") ORDER BY m.last_reply_at_ms DESC, m.id DESC LIMIT ?2;",
    [DB_STMT_FOLLOW_THREAD] =
        "INSERT OR IGNORE INTO thread_follows (channel_id, parent_id) VALUES (?1, ?2);",
    [DB_STMT_UNFOLLOW_THREAD] =
        "DELETE FROM thread_follows WHERE channel_id = ?1 AND parent_id = ?2;",
    [DB_STMT_SAVE_DRAFT] =
        "INSERT INTO drafts (channel_id, parent_id, body, updated_at_ms) VALUES (?1, ?2, ?3, ?4) "
        "ON CONFLICT (channel_id, parent_id) DO UPDATE SET body = excluded.body,"
        " updated_at_ms = excluded.updated_at_ms;",
    [DB_STMT_DELETE_DRAFT] = "DELETE FROM drafts WHERE channel_id = ?1 AND parent_id = ?2;",
    [DB_STMT_LOAD_DRAFTS] =
        "SELECT channel_id, parent_id, body, updated_at_ms FROM drafts ORDER BY updated_at_ms DESC;",
    [DB_STMT_OUTBOX_ENQUEUE] =
        "INSERT INTO pending_outbox (channel_id, parent_id, broadcast_to_channel, msg_kind,"
        " target_message_id, client_nonce, body, created_at_ms) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8);",
    [DB_STMT_OUTBOX_LOAD] =
        "SELECT id, channel_id, parent_id, broadcast_to_channel, msg_kind, target_message_id,"
        " client_nonce, body, created_at_ms FROM pending_outbox ORDER BY id ASC;",
    [DB_STMT_OUTBOX_REMOVE] = "DELETE FROM pending_outbox WHERE client_nonce = ?1;",
    [DB_STMT_DELETE_CHANNEL_DRAFTS] = "DELETE FROM drafts WHERE channel_id = ?1;",
    [DB_STMT_DELETE_CHANNEL_OUTBOX] = "DELETE FROM pending_outbox WHERE channel_id = ?1;",
    [DB_STMT_DELETE_CHANNEL_FOLLOWS] = "DELETE FROM thread_follows WHERE channel_id = ?1;",
    [DB_STMT_UPSERT_BOOKMARK] =
        "INSERT INTO bookmarks (message_id, channel_id, author_id, saved_at_ms, due_at_ms, status, preview) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7) "
        "ON CONFLICT(message_id) DO UPDATE SET "
        "channel_id = excluded.channel_id, author_id = excluded.author_id, "
        "saved_at_ms = excluded.saved_at_ms, due_at_ms = excluded.due_at_ms, "
        "status = excluded.status, preview = excluded.preview;",
    [DB_STMT_DELETE_BOOKMARK] = "DELETE FROM bookmarks WHERE message_id = ?1;",
    [DB_STMT_CLEAR_BOOKMARKS] = "DELETE FROM bookmarks;",
    [DB_STMT_LOAD_BOOKMARKS] =
        "SELECT message_id, channel_id, author_id, saved_at_ms, due_at_ms, status, preview "
        "FROM bookmarks ORDER BY saved_at_ms DESC LIMIT ?1;",
    [DB_STMT_UPSERT_REMINDER] =
        "INSERT INTO reminders (id, channel_id, message_id, remind_at_ms, created_at_ms, state, text) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7) "
        "ON CONFLICT(id) DO UPDATE SET "
        "channel_id = excluded.channel_id, message_id = excluded.message_id, "
        "remind_at_ms = excluded.remind_at_ms, created_at_ms = excluded.created_at_ms, "
        "state = excluded.state, text = excluded.text;",
    [DB_STMT_DELETE_REMINDER] = "DELETE FROM reminders WHERE id = ?1;",
    [DB_STMT_CLEAR_REMINDERS] = "DELETE FROM reminders;",
    [DB_STMT_LOAD_REMINDERS] =
        "SELECT id, channel_id, message_id, remind_at_ms, created_at_ms, state, text "
        "FROM reminders ORDER BY remind_at_ms ASC LIMIT ?1;",
    [DB_STMT_UPSERT_SCHEDULED_DRAFT] =
        "INSERT INTO scheduled_drafts (scheduled_id, channel_id, deliver_at_ms, body) "
        "VALUES (?1, ?2, ?3, ?4) "
        "ON CONFLICT(scheduled_id) DO UPDATE SET "
        "channel_id = excluded.channel_id, deliver_at_ms = excluded.deliver_at_ms, "
        "body = excluded.body;",
    [DB_STMT_DELETE_SCHEDULED_DRAFT] = "DELETE FROM scheduled_drafts WHERE scheduled_id = ?1;",
    [DB_STMT_LOAD_SCHEDULED_DRAFTS] =
        "SELECT scheduled_id, channel_id, deliver_at_ms, body "
        "FROM scheduled_drafts ORDER BY deliver_at_ms ASC LIMIT ?1;",
    [DB_STMT_UPSERT_CHANNEL_PREFS] =
        "INSERT INTO channel_prefs (channel_id, notify_level, is_muted) VALUES (?1, ?2, ?3) "
        "ON CONFLICT(channel_id) DO UPDATE SET "
        "notify_level = excluded.notify_level, is_muted = excluded.is_muted;",
    [DB_STMT_LOAD_CHANNEL_PREFS] = "SELECT channel_id, notify_level, is_muted FROM channel_prefs;",
    [DB_STMT_INSERT_ACTIVITY] =
        "INSERT OR IGNORE INTO activity (message_id, channel_id, author_id, kind, at_ms, is_read, preview) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7);",
    [DB_STMT_TRIM_ACTIVITY] =
        "DELETE FROM activity WHERE message_id NOT IN "
        "(SELECT message_id FROM activity ORDER BY at_ms DESC LIMIT ?1);",
    [DB_STMT_MARK_ACTIVITY_READ] = "UPDATE activity SET is_read = 1 WHERE message_id = ?1;",
    [DB_STMT_MARK_ALL_ACTIVITY_READ] = "UPDATE activity SET is_read = 1;",
    [DB_STMT_LOAD_ACTIVITY] =
        "SELECT message_id, channel_id, author_id, kind, at_ms, is_read, preview "
        "FROM activity ORDER BY at_ms DESC LIMIT ?1;",
    [DB_STMT_GET_PERSONAL_SYNC_VER] =
        "SELECT version FROM personal_sync_meta WHERE id = 1;",
    [DB_STMT_SET_PERSONAL_SYNC_VER] =
        "INSERT INTO personal_sync_meta (id, version) VALUES (1, ?1) "
        "ON CONFLICT(id) DO UPDATE SET version = excluded.version;",
};


// ===========================================================================
// Open / migrate
// ===========================================================================

ErrCode db_exec(DbContext *db, const char *sql) {
    // Only ever called with the compile-time constant strings above.
    char *message = NULL;
    if (sqlite3_exec(db->handle, sql, NULL, NULL, &message) != SQLITE_OK) {
        LOG_ERROR("sqlite exec failed: %s (%d)", message != NULL ? message : "?", sqlite3_extended_errcode(db->handle));
        sqlite3_free(message);
        return ERR_DB;
    }
    return ERR_OK;
}

static ErrCode db_get_user_version(DbContext *db, int *out_version) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db->handle, "PRAGMA user_version;", -1, &stmt, NULL) != SQLITE_OK) {
        return ERR_DB;
    }
    ErrCode err = ERR_DB;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        *out_version = sqlite3_column_int(stmt, 0);
        err = ERR_OK;
    }
    sqlite3_finalize(stmt);
    return err;
}

// Runs one migration step atomically: all of it or none of it.
static ErrCode db_apply_step(DbContext *db, const char *sql) {
    ErrCode err = db_exec(db, "BEGIN;");
    if (err != ERR_OK) {
        return err;
    }
    err = db_exec(db, sql);
    if (err != ERR_OK) {
        db_exec(db, "ROLLBACK;");
        return err;
    }
    return db_exec(db, "COMMIT;");
}

ErrCode db_migrate(DbContext *db) {
    int version = 0;
    ErrCode err = db_get_user_version(db, &version);
    if (err != ERR_OK) {
        return err;
    }
    if (version > DB_SCHEMA_VERSION) {
        LOG_ERROR("database schema v%d is newer than this build (v%d)", version, DB_SCHEMA_VERSION);
        return ERR_DB;
    }
    if (version < 1) {
        err = db_apply_step(db, DB_SCHEMA_V1);
    }
    if (err == ERR_OK && version < 2) {
        err = db_apply_step(db, DB_SCHEMA_V2);
    }
    if (err == ERR_OK && version < 3) {
        err = db_apply_step(db, DB_SCHEMA_V3);
    }
    if (err == ERR_OK && version < 4) {
        err = db_apply_step(db, DB_SCHEMA_V4);
    }
    if (err == ERR_OK && version < 5) {
        err = db_apply_step(db, DB_SCHEMA_V5);
    }
    if (err == ERR_OK && version < 6) {
        err = db_apply_step(db, DB_SCHEMA_V6);
    }
    if (err == ERR_OK && version < 7) {
        err = db_apply_step(db, DB_SCHEMA_V7);
    }
    if (err == ERR_OK && version < 8) {
        err = db_apply_step(db, DB_SCHEMA_V8);
    }
    if (err == ERR_OK && version < 9) {
        err = db_apply_step(db, DB_SCHEMA_V9);
    }
    if (err == ERR_OK && version < 10) {
        err = db_apply_step(db, DB_SCHEMA_V10);
    }
    if (err == ERR_OK && version < 11) {
        err = db_apply_step(db, DB_SCHEMA_V11);
    }
    if (err == ERR_OK && version < 12) {
        err = db_apply_step(db, DB_SCHEMA_V12);
    }
    if (err == ERR_OK && version < 13) {
        err = db_apply_step(db, DB_SCHEMA_V13);
    }
    return err;
}

ErrCode db_configure(DbContext *db) {
    // WAL keeps readers and the writer from blocking each other and makes
    // small inserts cheap; NORMAL sync is durable across app crashes.
    ErrCode err = db_exec(db, "PRAGMA journal_mode = WAL;");
    if (err == ERR_OK) {
        err = db_exec(db, "PRAGMA synchronous = NORMAL;");
    }
    return err;
}

ErrCode db_prepare_statements(DbContext *db) {
    for (size_t i = 0; i < DB_STMT_COUNT; i++) {
        if (sqlite3_prepare_v2(db->handle, DB_SQL[i], -1, &db->stmts[i], NULL) != SQLITE_OK) {
            LOG_ERROR("sqlite prepare failed: %s", sqlite3_errmsg(db->handle));
            return ERR_DB;
        }
    }
    return ERR_OK;
}

ErrCode db_open(const char *path, DbContext **out_db) {
    if (path == NULL || out_db == NULL) {
        return ERR_INVALID_ARG;
    }
    DbContext *db = calloc(1, sizeof(*db));
    if (db == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_OK;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    if (sqlite3_open_v2(path, &db->handle, flags, NULL) != SQLITE_OK) {
        LOG_ERROR("could not open database: %s", sqlite3_errmsg(db->handle));
        err = ERR_DB;
        goto cleanup;
    }
    // The file holds the session token: owner read/write only. SQLite gives
    // the -wal and -shm files the same permissions as the main file.
    if (path[0] != ':') {
        chmod(path, S_IRUSR | S_IWUSR);
    }
    err = db_configure(db);
    if (err == ERR_OK) {
        err = db_migrate(db);
    }
    if (err == ERR_OK) {
        err = db_prepare_statements(db);
    }

cleanup:
    if (err != ERR_OK) {
        db_close(&db);
        return err;
    }
    *out_db = db;
    return ERR_OK;
}

void db_close(DbContext **db) {
    if (db == NULL || *db == NULL) {
        return;
    }
    DbContext *ctx = *db;
    for (size_t i = 0; i < DB_STMT_COUNT; i++) {
        sqlite3_finalize(ctx->stmts[i]);  // NULL-safe.
    }
    sqlite3_close(ctx->handle);
    crypt_vfs_destroy(&ctx->vfs);  // After the last file using it is closed.
    free(ctx);
    *db = NULL;
}

ErrCode db_begin(DbContext *db) {
    return (db == NULL) ? ERR_INVALID_ARG : db_exec(db, "BEGIN;");
}

ErrCode db_commit(DbContext *db) {
    return (db == NULL) ? ERR_INVALID_ARG : db_exec(db, "COMMIT;");
}

// ===========================================================================
// Helpers
// ===========================================================================

sqlite3_stmt *db_stmt(DbContext *db, DbStmt which) {
    sqlite3_stmt *stmt = db->stmts[which];
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return stmt;
}

StrSlice db_column_text(sqlite3_stmt *stmt, int column) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    int bytes = sqlite3_column_bytes(stmt, column);
    if (text == NULL || bytes < 0) {
        return str_make("", 0);
    }
    return str_make((const char *)text, (size_t)bytes);
}

uint64_t db_column_id(sqlite3_stmt *stmt, int column) {
    sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    return (value > 0) ? (uint64_t)value : 0u;
}

bool db_id_fits(uint64_t id) {
    return id <= (uint64_t)INT64_MAX;
}

// Names and bodies from disk must look exactly like what the protocol allows.
bool db_text_is_sane(StrSlice s, size_t max_len, bool allow_empty) {
    if (s.len > max_len || (!allow_empty && s.len == 0)) {
        return false;
    }
    return utf8_is_valid(s.ptr, s.len);
}

ErrCode db_bind_id(sqlite3_stmt *stmt, int index, uint64_t id) {
    if (!db_id_fits(id)) {
        return ERR_INVALID_ARG;
    }
    return (sqlite3_bind_int64(stmt, index, (sqlite3_int64)id) == SQLITE_OK) ? ERR_OK : ERR_DB;
}

ErrCode db_bind_text(sqlite3_stmt *stmt, int index, StrSlice text) {
    if (text.len > (size_t)INT32_MAX) {
        return ERR_INVALID_ARG;
    }
    // SQLITE_TRANSIENT: SQLite copies, so callers' buffers may be reused.
    int rc = sqlite3_bind_text(stmt, index, text.ptr, (int)text.len, SQLITE_TRANSIENT);
    return (rc == SQLITE_OK) ? ERR_OK : ERR_DB;
}

// A blob of exactly `len` bytes, or NULL when !is_set.
ErrCode db_bind_optional_blob(sqlite3_stmt *stmt, int index, bool is_set, const uint8_t *bytes, size_t len) {
    int rc = is_set ? sqlite3_bind_blob(stmt, index, bytes, (int)len, SQLITE_TRANSIENT) : sqlite3_bind_null(stmt, index);
    return (rc == SQLITE_OK) ? ERR_OK : ERR_DB;
}

// Steps a write whose parameters are bound; reports whether a row changed.
ErrCode db_step_write(DbContext *db, sqlite3_stmt *stmt, ErrCode bind_err, bool *out_changed) {
    int rc = (bind_err == ERR_OK) ? sqlite3_step(stmt) : SQLITE_MISUSE;
    sqlite3_reset(stmt);
    if (rc != SQLITE_DONE) {
        if (bind_err == ERR_OK) {
            LOG_ERROR("db write failed: %s", sqlite3_errmsg(db->handle));
        }
        return (bind_err != ERR_OK) ? bind_err : ERR_DB;
    }
    if (out_changed != NULL) {
        *out_changed = sqlite3_changes(db->handle) > 0;
    }
    return ERR_OK;
}

// ===========================================================================
// Writes
// ===========================================================================

static ErrCode db_upsert_named(DbContext *db, DbStmt which, uint64_t id, StrSlice name) {
    if (db == NULL || id == 0 || !db_text_is_sane(name, DB_MAX_NAME_BYTES, false)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, which);
    ErrCode err = db_bind_id(stmt, 1, id);
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 2, name);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_upsert_user(DbContext *db, uint64_t id, StrSlice name) {
    return db_upsert_named(db, DB_STMT_UPSERT_USER, id, name);
}

ErrCode db_upsert_channel(DbContext *db, uint64_t id, StrSlice name) {
    return db_upsert_named(db, DB_STMT_UPSERT_CHANNEL, id, name);
}

ErrCode db_upsert_dm(DbContext *db, uint64_t id, uint64_t peer_id) {
    if (db == NULL || id == 0 || peer_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_UPSERT_DM);
    ErrCode err = db_bind_id(stmt, 1, id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, peer_id);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_upsert_group_dm(DbContext *db, uint64_t id) {
    if (db == NULL || id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_UPSERT_GROUP_DM);
    ErrCode err = db_bind_id(stmt, 1, id);
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_insert_member(DbContext *db, uint64_t channel_id, uint64_t user_id) {
    if (db == NULL || channel_id == 0 || user_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_INSERT_MEMBER);
    ErrCode err = db_bind_id(stmt, 1, channel_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, user_id);
    }
    return db_step_write(db, stmt, err, NULL);
}

// Parameters first..first+10: the 7 attachment columns + 4 E2EE columns, or NULLs.
static ErrCode db_bind_attachment(sqlite3_stmt *stmt, int first, const DbMessage *msg) {
    int rc = SQLITE_OK;
    if (!msg->has_attachment) {
        for (int i = first; i < first + 11 && rc == SQLITE_OK; i++) {
            rc = sqlite3_bind_null(stmt, i);
        }
        return (rc == SQLITE_OK) ? ERR_OK : ERR_DB;
    }
    const Attachment *att = &msg->attachment;
    rc = sqlite3_bind_blob(stmt, first, att->sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, first + 1, (sqlite3_int64)att->size);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, first + 2, (int)att->kind);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, first + 3, (int)att->width);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int(stmt, first + 4, (int)att->height);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(stmt, first + 5, (sqlite3_int64)att->duration_ms);
    }
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(stmt, first + 6, att->name, (int)att->name_len, SQLITE_TRANSIENT);
    }
    if (rc == SQLITE_OK) {
        if (att->e2ee.is_encrypted) {
            rc = sqlite3_bind_blob(stmt, first + 7, att->e2ee.cipher_sha256,
                                   (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT);
            if (rc == SQLITE_OK) {
                rc = sqlite3_bind_int64(stmt, first + 8, (sqlite3_int64)att->e2ee.cipher_size);
            }
            if (rc == SQLITE_OK) {
                rc = sqlite3_bind_blob(stmt, first + 9, att->e2ee.file_key,
                                       (int)ATTACH_FILE_KEY_BYTES, SQLITE_TRANSIENT);
            }
            if (rc == SQLITE_OK) {
                rc = sqlite3_bind_blob(stmt, first + 10, att->e2ee.file_header,
                                       (int)ATTACH_FILE_HEADER_BYTES, SQLITE_TRANSIENT);
            }
        } else {
            for (int i = first + 7; i < first + 11 && rc == SQLITE_OK; i++) {
                rc = sqlite3_bind_null(stmt, i);
            }
        }
    }
    return (rc == SQLITE_OK) ? ERR_OK : ERR_DB;
}

// A message is text, an attachment, both, or a deletion tombstone.
static bool db_message_is_sane(const DbMessage *msg) {
    if (msg->is_deleted) {
        return !msg->has_attachment && msg->body.len == 0;
    }
    if (msg->has_attachment) {
        return attachment_is_valid(&msg->attachment) &&
               db_text_is_sane(msg->body, DB_MAX_BODY_BYTES, true);
    }
    return db_text_is_sane(msg->body, DB_MAX_BODY_BYTES, false);
}

ErrCode db_insert_message(DbContext *db, const DbMessage *msg, int64_t received_at_ms,
                          bool *out_is_new) {
    if (db == NULL || msg == NULL || msg->id == 0 || msg->channel_id == 0 ||
        !db_message_is_sane(msg)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_INSERT_MESSAGE);
    ErrCode err = db_bind_id(stmt, 1, msg->id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, msg->channel_id);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 3, msg->author_id);
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 4, msg->body);
    }
    if (err == ERR_OK && (sqlite3_bind_int64(stmt, 5, msg->sent_at_ms) != SQLITE_OK ||
                          sqlite3_bind_int64(stmt, 6, received_at_ms) != SQLITE_OK)) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_attachment(stmt, 7, msg);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 18, msg->parent_id);
    }
    if (err == ERR_OK && (sqlite3_bind_int(stmt, 19, msg->broadcast_to_channel ? 1 : 0) != SQLITE_OK ||
                          sqlite3_bind_int64(stmt, 20, msg->edited_at_ms) != SQLITE_OK ||
                          sqlite3_bind_int(stmt, 21, msg->is_deleted ? 1 : 0) != SQLITE_OK)) {
        err = ERR_DB;
    }
    bool is_new = false;
    err = db_step_write(db, stmt, err, &is_new);
    if (err == ERR_OK && is_new && msg->parent_id != 0 && !msg->is_deleted) {
        sqlite3_stmt *bump = db_stmt(db, DB_STMT_BUMP_PARENT_REPLY);
        ErrCode berr = db_bind_id(bump, 1, msg->parent_id);
        if (berr == ERR_OK && sqlite3_bind_int64(bump, 2, msg->sent_at_ms) != SQLITE_OK) {
            berr = ERR_DB;
        }
        err = db_step_write(db, bump, berr, NULL);
    }
    if (out_is_new != NULL) {
        *out_is_new = is_new;
    }
    return err;
}

ErrCode db_set_last_read(DbContext *db, uint64_t channel_id, uint64_t message_id) {
    if (db == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SET_LAST_READ);
    ErrCode err = db_bind_id(stmt, 1, channel_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, message_id);
    }
    return db_step_write(db, stmt, err, NULL);
}

// ===========================================================================
// Reads
// ===========================================================================

// One rendition at columns (sha, size); false when absent or malformed.
static bool db_read_avatar_ref(sqlite3_stmt *stmt, int column, AvatarRef *out) {
    const void *sha = sqlite3_column_blob(stmt, column);
    sqlite3_int64 size = sqlite3_column_int64(stmt, column + 1);
    if (sha == NULL || sqlite3_column_bytes(stmt, column) != (int)ATTACH_SHA256_BYTES || size <= 0) {
        return false;
    }
    memcpy(out->sha256, sha, ATTACH_SHA256_BYTES);
    out->size = (uint64_t)size;
    return avatar_ref_is_valid(out);
}

// Columns 2..9 of LOAD_USERS. Text that fails the profile rules (a
// tampered file) reads as "no profile", like a missing row.
static void db_read_user_profile(sqlite3_stmt *stmt, DbUser *user) {
    user->profile_rev = db_column_id(stmt, 2);
    user->display_name = db_column_text(stmt, 3);
    user->status = db_column_text(stmt, 4);
    user->bio = db_column_text(stmt, 5);
    if (!profile_display_name_is_valid(user->display_name) || !profile_status_is_valid(user->status) ||
        !profile_bio_is_valid(user->bio)) {
        user->profile_rev = 0;
        user->display_name = str_make("", 0);
        user->status = str_make("", 0);
        user->bio = str_make("", 0);
    }
    AvatarPair pair = {.has_avatar = true};
    if (db_read_avatar_ref(stmt, 6, &pair.small) && db_read_avatar_ref(stmt, 8, &pair.large)) {
        user->avatar = pair;
    }
    // Part 9: columns 10..14 carry peer E2EE identity bundle and TOFU pin.
    user->e2ee.user_id = user->id;
    const void *ed = sqlite3_column_blob(stmt, 10);
    const void *x = sqlite3_column_blob(stmt, 11);
    const void *sig = sqlite3_column_blob(stmt, 12);
    if (ed != NULL && x != NULL && sig != NULL &&
        sqlite3_column_bytes(stmt, 10) == (int)DB_E2EE_PK_BYTES &&
        sqlite3_column_bytes(stmt, 11) == (int)DB_E2EE_PK_BYTES &&
        sqlite3_column_bytes(stmt, 12) == (int)DB_E2EE_SIG_BYTES) {
        user->e2ee.has_key = true;
        memcpy(user->e2ee.ed25519_pk, ed, DB_E2EE_PK_BYTES);
        memcpy(user->e2ee.x25519_pk, x, DB_E2EE_PK_BYTES);
        memcpy(user->e2ee.signature, sig, DB_E2EE_SIG_BYTES);
    }
    const void *pin = sqlite3_column_blob(stmt, 13);
    if (pin != NULL && sqlite3_column_bytes(stmt, 13) == (int)DB_E2EE_PK_BYTES) {
        user->e2ee.has_pin = true;
        memcpy(user->e2ee.pinned_ed25519_pk, pin, DB_E2EE_PK_BYTES);
    }
    user->e2ee.key_changed = sqlite3_column_int(stmt, 14) != 0;
}

ErrCode db_load_users(DbContext *db, DbUserVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_USERS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DbUser user = {.id = db_column_id(stmt, 0), .name = db_column_text(stmt, 1)};
        if (user.id != 0 && db_text_is_sane(user.name, DB_MAX_NAME_BYTES, false)) {
            db_read_user_profile(stmt, &user);
            visit(&user, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_load_channels(DbContext *db, uint64_t self_user_id, DbChannelVisitor visit,
                         void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_CHANNELS);
    if (db_bind_id(stmt, 1, self_user_id) != ERR_OK) {
        return ERR_DB;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        sqlite3_int64 unread = sqlite3_column_int64(stmt, 4);
        DbChannel channel = {
            .id = db_column_id(stmt, 0),
            .name = db_column_text(stmt, 1),
            .last_read_id = db_column_id(stmt, 2),
            .last_message_id = db_column_id(stmt, 3),
            .unread_count = (unread > 0 && unread < (sqlite3_int64)UINT32_MAX) ? (uint32_t)unread : 0u,
            .last_reaction_seq = db_column_id(stmt, 5),
            .dm_peer_id = db_column_id(stmt, 6),
            .kind = (DbChannelKind)sqlite3_column_int(stmt, 7),
        };
        if (channel.dm_peer_id != 0) {
            channel.kind = DB_CHANNEL_DM;
        }
        bool is_nameless = channel.dm_peer_id != 0 || channel.kind == DB_CHANNEL_GROUP_DM;
        bool is_name_ok = is_nameless ? channel.name.len == 0 : db_text_is_sane(channel.name, DB_MAX_NAME_BYTES, false);
        if (channel.id != 0 && is_name_ok) {
            visit(&channel, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_load_members(DbContext *db, DbMemberVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_MEMBERS);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        visit(db_column_id(stmt, 0), db_column_id(stmt, 1), userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

static DbStmt db_page_stmt(DbPageKind kind) {
    switch (kind) {
    case DB_PAGE_LATEST: return DB_STMT_PAGE_LATEST;
    case DB_PAGE_BEFORE: return DB_STMT_PAGE_BEFORE;
    case DB_PAGE_AFTER:  return DB_STMT_PAGE_AFTER;
    }
    return DB_STMT_PAGE_LATEST;
}

// Reads the 7 attachment columns starting at `first`. Returns false when the
// row has none, or when stored values are out of range (tampered file).
static bool db_read_attachment(sqlite3_stmt *stmt, int first, Attachment *out) {
    const void *sha = sqlite3_column_blob(stmt, first);
    if (sha == NULL || sqlite3_column_bytes(stmt, first) != (int)ATTACH_SHA256_BYTES) {
        return false;
    }
    Attachment att = {0};
    memcpy(att.sha256, sha, ATTACH_SHA256_BYTES);
    att.size = db_column_id(stmt, first + 1);
    uint64_t kind = db_column_id(stmt, first + 2);
    uint64_t width = db_column_id(stmt, first + 3);
    uint64_t height = db_column_id(stmt, first + 4);
    uint64_t duration = db_column_id(stmt, first + 5);
    if (kind > ATTACH_KIND_VIDEO || width > ATTACH_MAX_DIMENSION || height > ATTACH_MAX_DIMENSION ||
        duration > ATTACH_MAX_DURATION_MS) {
        return false;
    }
    att.kind = (AttachKind)kind;
    att.width = (uint16_t)width;
    att.height = (uint16_t)height;
    att.duration_ms = (uint32_t)duration;
    if (!attachment_set_name(&att, db_column_text(stmt, first + 6)) || !attachment_is_valid(&att)) {
        return false;
    }
    // Part 9: optional encrypted DM attachment columns (first + 7..10).
    const void *csha = sqlite3_column_blob(stmt, first + 7);
    uint64_t csize = db_column_id(stmt, first + 8);
    const void *fkey = sqlite3_column_blob(stmt, first + 9);
    const void *fhdr = sqlite3_column_blob(stmt, first + 10);
    if (csha != NULL && fkey != NULL && fhdr != NULL &&
        sqlite3_column_bytes(stmt, first + 7) == (int)ATTACH_SHA256_BYTES &&
        sqlite3_column_bytes(stmt, first + 9) == (int)ATTACH_FILE_KEY_BYTES &&
        sqlite3_column_bytes(stmt, first + 10) == (int)ATTACH_FILE_HEADER_BYTES &&
        csize >= 1 && csize <= ATTACH_MAX_BYTES) {
        att.e2ee.is_encrypted = true;
        memcpy(att.e2ee.cipher_sha256, csha, ATTACH_SHA256_BYTES);
        att.e2ee.cipher_size = csize;
        memcpy(att.e2ee.file_key, fkey, ATTACH_FILE_KEY_BYTES);
        memcpy(att.e2ee.file_header, fhdr, ATTACH_FILE_HEADER_BYTES);
    }
    *out = att;
    return true;
}

void db_visit_message_row(sqlite3_stmt *stmt, uint64_t channel_id_override, DbMessageVisitor visit,
                          void *userdata) {
    sqlite3_int64 rcount = sqlite3_column_int64(stmt, 18);
    DbMessage msg = {
        .id = db_column_id(stmt, 0),
        .channel_id = (channel_id_override != 0) ? channel_id_override : db_column_id(stmt, 22),
        .author_id = db_column_id(stmt, 1),
        .author_name = db_column_text(stmt, 2),
        .body = db_column_text(stmt, 3),
        .sent_at_ms = sqlite3_column_int64(stmt, 4),
        .parent_id = db_column_id(stmt, 16),
        .broadcast_to_channel = sqlite3_column_int(stmt, 17) != 0,
        .reply_count = (rcount > 0 && rcount <= (sqlite3_int64)UINT32_MAX) ? (uint32_t)rcount : 0u,
        .last_reply_at_ms = sqlite3_column_int64(stmt, 19),
        .edited_at_ms = sqlite3_column_int64(stmt, 20),
        .is_deleted = sqlite3_column_int(stmt, 21) != 0,
    };
    msg.has_attachment = !msg.is_deleted && db_read_attachment(stmt, 5, &msg.attachment);
    if (msg.id == 0 || !db_message_is_sane(&msg) ||
        !db_text_is_sane(msg.author_name, DB_MAX_NAME_BYTES, true)) {
        LOG_WARN("skipping stored message that fails validation");
        return;
    }
    visit(&msg, userdata);
}

ErrCode db_load_page(DbContext *db, uint64_t channel_id, DbPageKind kind, uint64_t anchor_id,
                     uint32_t limit, DbMessageVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, db_page_stmt(kind));
    ErrCode err = db_bind_id(stmt, 1, channel_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, anchor_id);
    }
    if (err == ERR_OK && sqlite3_bind_int64(stmt, 3, (sqlite3_int64)limit) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err != ERR_OK) {
        return err;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        db_visit_message_row(stmt, channel_id, visit, userdata);
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

// ===========================================================================
// Session
// ===========================================================================

static bool db_copy_cstr(char *dst, size_t cap, StrSlice src) {
    if (src.len >= cap || !utf8_is_valid(src.ptr, src.len)) {
        return false;
    }
    memcpy(dst, src.ptr, src.len);
    dst[src.len] = '\0';
    return true;
}

ErrCode db_load_session(DbContext *db, DbSession *out_session) {
    if (db == NULL || out_session == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_SESSION);
    int rc = sqlite3_step(stmt);
    ErrCode err = (rc == SQLITE_DONE) ? ERR_NOT_FOUND : ERR_DB;
    if (rc == SQLITE_ROW) {
        DbSession s = {0};
        const void *token = sqlite3_column_blob(stmt, 3);
        int token_len = sqlite3_column_bytes(stmt, 3);
        const void *identity = sqlite3_column_blob(stmt, 4);
        int identity_len = sqlite3_column_bytes(stmt, 4);
        const void *sealed = sqlite3_column_blob(stmt, 5);
        int sealed_len = sqlite3_column_bytes(stmt, 5);
        bool is_ok = db_copy_cstr(s.server, sizeof(s.server), db_column_text(stmt, 0)) &&
                     db_copy_cstr(s.user_name, sizeof(s.user_name), db_column_text(stmt, 1));
        s.user_id = db_column_id(stmt, 2);
        if (token != NULL && token_len == (int)DB_LEGACY_TOKEN_BYTES) {
            memcpy(s.legacy_token, token, DB_LEGACY_TOKEN_BYTES);
            s.has_legacy_token = true;
        }
        if (identity != NULL && identity_len == (int)DB_IDENTITY_BYTES) {
            memcpy(s.hub_identity, identity, DB_IDENTITY_BYTES);
            s.has_hub_identity = true;
        }
        if (sealed != NULL && sealed_len == (int)DB_E2EE_SEALED_ID_BYTES) {
            memcpy(s.e2ee_sealed_identity, sealed, DB_E2EE_SEALED_ID_BYTES);
            s.has_e2ee_sealed_identity = true;
        }
        err = is_ok ? ERR_OK : ERR_DB;
        if (is_ok) {
            *out_session = s;
        }
        memset(&s, 0, sizeof(s));  // Do not leave the token on the stack.
    }
    sqlite3_reset(stmt);
    return err;
}

ErrCode db_save_session(DbContext *db, const DbSession *session) {
    if (db == NULL || session == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SAVE_SESSION);
    ErrCode err = db_bind_text(stmt, 1, str_from_cstr(session->server));
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 2, str_from_cstr(session->user_name));
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 3, session->user_id);
    }
    if (err == ERR_OK) {
        err = db_bind_optional_blob(stmt, 4, session->has_legacy_token, session->legacy_token, DB_LEGACY_TOKEN_BYTES);
    }
    if (err == ERR_OK) {
        // NULL keeps the pinned identity (COALESCE in the SQL).
        err = db_bind_optional_blob(stmt, 5, session->has_hub_identity, session->hub_identity, DB_IDENTITY_BYTES);
    }
    if (err == ERR_OK) {
        err = db_bind_optional_blob(stmt, 6, session->has_e2ee_sealed_identity,
                                    session->e2ee_sealed_identity, DB_E2EE_SEALED_ID_BYTES);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_forget_hub_identity(DbContext *db) {
    if (db == NULL) {
        return ERR_INVALID_ARG;
    }
    return db_step_write(db, db_stmt(db, DB_STMT_FORGET_IDENTITY), ERR_OK, NULL);
}

// ===========================================================================
// Profiles (Part 5)
// ===========================================================================

static ErrCode db_bind_avatar_ref(sqlite3_stmt *stmt, int index, bool is_set, const AvatarRef *ref) {
    ErrCode err = db_bind_optional_blob(stmt, index, is_set, ref->sha256, ATTACH_SHA256_BYTES);
    if (err != ERR_OK) {
        return err;
    }
    int rc = is_set ? sqlite3_bind_int64(stmt, index + 1, (sqlite3_int64)ref->size) : sqlite3_bind_null(stmt, index + 1);
    return (rc == SQLITE_OK) ? ERR_OK : ERR_DB;
}

ErrCode db_set_profile(DbContext *db, const DbProfile *profile) {
    if (db == NULL || profile == NULL || profile->user_id == 0 || profile->revision == 0 ||
        !avatar_pair_is_valid(&profile->avatar)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SET_PROFILE);
    ErrCode err = db_bind_id(stmt, 1, profile->user_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, profile->revision);
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 3, str_from_cstr(profile->display_name));
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 4, str_from_cstr(profile->status));
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 5, str_from_cstr(profile->bio));
    }
    if (err == ERR_OK) {
        err = db_bind_avatar_ref(stmt, 6, profile->avatar.has_avatar, &profile->avatar.small);
    }
    if (err == ERR_OK) {
        err = db_bind_avatar_ref(stmt, 8, profile->avatar.has_avatar, &profile->avatar.large);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_set_peer_identity(DbContext *db, const DbPeerIdentity *peer) {
    if (db == NULL || peer == NULL || peer->user_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_SET_PEER_IDENTITY);
    ErrCode err = db_bind_id(stmt, 1, peer->user_id);
    if (err == ERR_OK) {
        err = db_bind_optional_blob(stmt, 2, peer->has_key, peer->ed25519_pk, DB_E2EE_PK_BYTES);
    }
    if (err == ERR_OK) {
        err = db_bind_optional_blob(stmt, 3, peer->has_key, peer->x25519_pk, DB_E2EE_PK_BYTES);
    }
    if (err == ERR_OK) {
        err = db_bind_optional_blob(stmt, 4, peer->has_key, peer->signature, DB_E2EE_SIG_BYTES);
    }
    if (err == ERR_OK) {
        err = db_bind_optional_blob(stmt, 5, peer->has_pin, peer->pinned_ed25519_pk, DB_E2EE_PK_BYTES);
    }
    if (err == ERR_OK && sqlite3_bind_int(stmt, 6, peer->key_changed ? 1 : 0) != SQLITE_OK) {
        err = ERR_DB;
    }
    return db_step_write(db, stmt, err, NULL);
}

// ===========================================================================
// Emotes and reactions (Part 4)
// ===========================================================================

ErrCode db_delete_emote(DbContext *db, uint64_t emote_id) {
    if (db == NULL || emote_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_DELETE_EMOTE);
    ErrCode err = db_bind_id(stmt, 1, emote_id);
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_upsert_emote(DbContext *db, const DbEmote *emote) {
    if (db == NULL || emote == NULL || emote->id == 0 || emote->sha256 == NULL ||
        !emote_name_is_valid(emote->name) || emote->size == 0 || emote->size > EMOTE_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_UPSERT_EMOTE);
    ErrCode err = db_bind_id(stmt, 1, emote->id);
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 2, emote->name);
    }
    if (err == ERR_OK &&
        (sqlite3_bind_blob(stmt, 3, emote->sha256, (int)ATTACH_SHA256_BYTES, SQLITE_TRANSIENT) != SQLITE_OK ||
         sqlite3_bind_int64(stmt, 4, (sqlite3_int64)emote->size) != SQLITE_OK)) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 5, emote->creator_id);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_load_emotes(DbContext *db, DbEmoteVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_EMOTES);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const void *sha = sqlite3_column_blob(stmt, 2);
        sqlite3_int64 size = sqlite3_column_int64(stmt, 3);
        DbEmote emote = {
            .id = db_column_id(stmt, 0),
            .name = db_column_text(stmt, 1),
            .sha256 = sha,
            .size = (size > 0) ? (uint64_t)size : 0u,
            .creator_id = db_column_id(stmt, 4),
        };
        bool is_sane = emote.id != 0 && sha != NULL &&
                       sqlite3_column_bytes(stmt, 2) == (int)ATTACH_SHA256_BYTES &&
                       emote_name_is_valid(emote.name) && emote.size > 0 && emote.size <= EMOTE_MAX_BYTES;
        if (is_sane) {
            visit(&emote, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}

ErrCode db_apply_reaction(DbContext *db, uint64_t channel_id, uint64_t message_id, uint64_t user_id,
                          StrSlice name, bool is_active, uint64_t seq) {
    if (db == NULL || channel_id == 0 || message_id == 0 || user_id == 0 || seq == 0 ||
        !emoji_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_APPLY_REACTION);
    ErrCode err = db_bind_id(stmt, 1, message_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, user_id);
    }
    if (err == ERR_OK) {
        err = db_bind_text(stmt, 3, name);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 4, channel_id);
    }
    if (err == ERR_OK && sqlite3_bind_int(stmt, 5, is_active ? 1 : 0) != SQLITE_OK) {
        err = ERR_DB;
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 6, seq);
    }
    return db_step_write(db, stmt, err, NULL);
}

ErrCode db_load_reactions(DbContext *db, uint64_t channel_id, uint64_t first_id, uint64_t last_id,
                          uint64_t self_user_id, DbReactionVisitor visit, void *userdata) {
    if (db == NULL || visit == NULL || channel_id == 0) {
        return ERR_INVALID_ARG;
    }
    sqlite3_stmt *stmt = db_stmt(db, DB_STMT_LOAD_REACTIONS);
    ErrCode err = db_bind_id(stmt, 1, channel_id);
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 2, first_id);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 3, last_id);
    }
    if (err == ERR_OK) {
        err = db_bind_id(stmt, 4, self_user_id);
    }
    if (err != ERR_OK) {
        return err;
    }
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        sqlite3_int64 count = sqlite3_column_int64(stmt, 2);
        DbReactionSummary r = {
            .message_id = db_column_id(stmt, 0),
            .name = db_column_text(stmt, 1),
            .count = (count > 0 && count < (sqlite3_int64)UINT32_MAX) ? (uint32_t)count : 0u,
            .is_mine = sqlite3_column_int(stmt, 3) == 1,
        };
        if (r.message_id != 0 && r.count > 0 && emoji_name_is_valid(r.name)) {
            visit(&r, userdata);
        }
    }
    sqlite3_reset(stmt);
    return (rc == SQLITE_DONE) ? ERR_OK : ERR_DB;
}
