# `server/features/messaging/` Notes

Message history: sending, editing, deleting, syncing and backfill.
## `db_messages.c`
- **File overview:** Message history, message metadata, edits, deletes and redaction. Owns its SQL as a `SdbStmtSql` list (`SDB_TABLE_MESSAGES`) that server_db.c prepares at open. Every query is a prepared statement with bound parameters; rows read back are validated like any stored input before they reach the wire.
- `[SDB_STMT_INSERT_MSG_META] =` — --- Part 12 (protocol v11) ---
- `static bool sdb_read_attachment(sqlite3_stmt *stmt, int first, Attachment *out) {` — Reads the 7 attachment columns starting at `first`. Rows from disk are untrusted: anything out of range means "no attachment" (and the row is then skipped by the sync visitor if it has no text either).
- `ErrCode sdb_record_message_meta(ServerDb *db, const SdbMessageMeta *meta) {` — Part 12 (protocol v11): zero-knowledge message metadata

## `db_messages.h`
- `ErrCode sdb_visit_messages_after(ServerDb *db, uint64_t channel_id, uint64_t after_id,` — Messages of one channel with id > after_id, oldest first, at most `limit`.
- `ErrCode sdb_max_message_id(ServerDb *db, uint64_t *out_id);` — Highest legacy message id in SQLite (0 when empty).
- `ErrCode sdb_mark_message_deleted(ServerDb *db, uint64_t target_message_id);` — Marks target_message_id deleted (and decrements parent's reply_count if it was a reply).
- `ErrCode sdb_record_is_redacted(ServerDb *db, uint64_t message_id, bool *out_redacted);` — True if `message_id` is a deleted POST or an EDIT targeting a deleted POST, so the hub stops serving old ciphertext on sync.
- `ErrCode sdb_redact_message(ServerDb *db, uint64_t channel_id, uint64_t message_id, uint64_t a...` — Moderation: marks any message (plaintext or E2EE) deleted, creating its metadata row when it has none. SYNC never serves it again.
