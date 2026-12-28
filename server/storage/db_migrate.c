#include <sqlite3.h>

#include "core/log.h"
#include "storage/server_db_internal.h"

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

static const char *const SDB_SCHEMA_V5 =
    "ALTER TABLE channels ADD COLUMN dm_user_lo INTEGER REFERENCES users(id);"
    "ALTER TABLE channels ADD COLUMN dm_user_hi INTEGER REFERENCES users(id);"
    "CREATE UNIQUE INDEX channels_by_dm_pair ON channels(dm_user_lo, dm_user_hi)"
    "  WHERE dm_user_lo IS NOT NULL;"
    "PRAGMA user_version = 5;";

static const char *const SDB_SCHEMA_V6 =
    "CREATE TABLE password_resets ("
    "  user_id       INTEGER PRIMARY KEY REFERENCES users(id),"
    "  code_hash     BLOB    NOT NULL CHECK (length(code_hash) = 32),"
    "  created_at_ms INTEGER NOT NULL,"
    "  expires_at_ms INTEGER NOT NULL"
    ");"
    "PRAGMA user_version = 6;";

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

static const char *const SDB_SCHEMA_V8 =
    "ALTER TABLE users ADD COLUMN e2ee_ed25519_pk BLOB;"
    "ALTER TABLE users ADD COLUMN e2ee_x25519_pk BLOB;"
    "ALTER TABLE users ADD COLUMN e2ee_bundle_sig BLOB;"
    "PRAGMA user_version = 8;";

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

static const char *const SDB_SCHEMA_V17 =
    "ALTER TABLE users ADD COLUMN is_bot INTEGER NOT NULL DEFAULT 0;"
    "ALTER TABLE users ADD COLUMN bot_scopes INTEGER NOT NULL DEFAULT 0;"
    "CREATE TABLE bot_commands ("
    "  id          INTEGER PRIMARY KEY,"
    "  bot_id      INTEGER NOT NULL REFERENCES users(id),"
    "  name        TEXT    NOT NULL UNIQUE CHECK (length(CAST(name AS BLOB)) BETWEEN 1 AND 32),"
    "  usage       TEXT    NOT NULL DEFAULT '' CHECK (length(CAST(usage AS BLOB)) <= 80),"
    "  description TEXT    NOT NULL DEFAULT '' CHECK (length(CAST(description AS BLOB)) <= 128)"
    ");"
    "CREATE TABLE webhooks ("
    "  id            INTEGER PRIMARY KEY,"
    "  bot_id        INTEGER NOT NULL REFERENCES users(id),"
    "  channel_id    INTEGER NOT NULL REFERENCES channels(id),"
    "  label         TEXT    NOT NULL DEFAULT '' CHECK (length(CAST(label AS BLOB)) <= 32),"
    "  secret_hash   BLOB    NOT NULL UNIQUE CHECK (length(secret_hash) = 32),"
    "  created_at_ms INTEGER NOT NULL,"
    "  last_used_ms  INTEGER NOT NULL DEFAULT 0,"
    "  delivered     INTEGER NOT NULL DEFAULT 0,"
    "  failed        INTEGER NOT NULL DEFAULT 0"
    ");"
    "PRAGMA user_version = 17;";

static const char *const SDB_SCHEMA_V18 =
    "CREATE TABLE pending_warnings ("
    "  id            INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  user_id       INTEGER NOT NULL REFERENCES users(id),"
    "  channel_id    INTEGER NOT NULL CHECK (channel_id > 0),"
    "  message_id    INTEGER NOT NULL,"
    "  by_user_id    INTEGER NOT NULL,"
    "  note          TEXT    NOT NULL DEFAULT '' CHECK (length(CAST(note AS BLOB)) <= 250),"
    "  created_at_ms INTEGER NOT NULL"
    ");"
    "CREATE INDEX pending_warnings_by_user ON pending_warnings(user_id, id);"
    "PRAGMA user_version = 18;";

static const char *const SDB_MIGRATIONS[] = {
    SDB_SCHEMA_V1,
    SDB_SCHEMA_V2,
    SDB_SCHEMA_V3,
    SDB_SCHEMA_V4,
    SDB_SCHEMA_V5,
    SDB_SCHEMA_V6,
    SDB_SCHEMA_V7,
    SDB_SCHEMA_V8,
    SDB_SCHEMA_V9,
    SDB_SCHEMA_V10,
    SDB_SCHEMA_V11,
    SDB_SCHEMA_V12,
    SDB_SCHEMA_V13,
    SDB_SCHEMA_V14,
    SDB_SCHEMA_V15,
    SDB_SCHEMA_V16,
    SDB_SCHEMA_V17,
    SDB_SCHEMA_V18,
};

#define SDB_SCHEMA_VERSION ((int)(sizeof(SDB_MIGRATIONS) / sizeof(SDB_MIGRATIONS[0])))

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

static ErrCode sdb_schema_version(ServerDb *db, int *out_version) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db->handle, "PRAGMA user_version;", -1, &stmt, NULL) != SQLITE_OK) {
        return ERR_DB;
    }
    int version = -1;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        version = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
    *out_version = version;
    return ERR_OK;
}

ErrCode sdb_migrate(ServerDb *db) {
    int version = -1;
    ErrCode err = sdb_schema_version(db, &version);
    if (err != ERR_OK) {
        return err;
    }
    if (version < 0 || version > SDB_SCHEMA_VERSION) {
        LOG_ERROR("server database schema v%d is not supported (want <= v%d)", version,
                  SDB_SCHEMA_VERSION);
        return ERR_DB;
    }
    for (int step = version; step < SDB_SCHEMA_VERSION && err == ERR_OK; step++) {
        err = sdb_migrate_step(db, SDB_MIGRATIONS[step]);
    }
    return err;
}
