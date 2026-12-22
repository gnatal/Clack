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

## `hub_messages.c`
- **File overview:** Sending plaintext and E2EE messages (posts, thread replies, edits, deletes): validation, persistence to the segment log and fan-out to synced member connections.
- `ErrCode hub_handle_open_dm(Hub *hub, HubConn *conn, const Packet *p) {` — Direct messages: any user may open one with any other user (or with themselves, for notes). The first OPEN_DM creates it and introduces it to both users; later ones only re-announce it to the asker, which is what lets their client switch to it.
- `if (!found || parent.channel_id != channel_id || parent.msg_kind != PROTO_MSG_POST ||` — Single-level threads: parent must exist in this channel, be a root POST, and not deleted.
- `bool is_edit = (p->data.send_e2ee.msg_kind == PROTO_MSG_EDIT);` — Strictly author-only: only the original message author may edit or delete it.
- `if (hub->channels[ch].is_shared) {` — Part 20: forward posts, threads, edits, deletes, and attachments in shared channels.
- `Packet msg = {0};` — The server's clock and the server's id: clients cannot backdate or reorder history.
- `hub_metrics_observe_fanout(&hub->metrics, hub_monotonic_us() - start_us);` — Part 13: /metrics fan-out latency histogram (encrypt + queue for all).

## `hub_sync.c`
- **File overview:** Scrollback: SYNC pages a channel's history (then its reaction changes) straight out of the mmap'd segment log; BACKFILL_ALL does the same across every channel the user belongs to.
- `if (rec->opcode == (uint8_t)PACKET_E2EE_MESSAGE || rec->opcode == (uint8_t)PACKET_MESSAGE) {` — Part 12: never serve ciphertext for deleted messages (or edits to them). Part 21: nor plaintext messages a moderator removed.
- `hub_send_raw(page->conn, &hdr, rec->payload);` — Zero-copy scrollback: encrypt straight out of the mmap'd segment into TX.
- `hub_bit_set(conn->synced_bits, (uint32_t)ch, false);` — Hold live messages back until this sync completes (ordering guarantee).
- `ErrCode err = seglog_visit_after(hub->seglog, channel_id, p->data.sync.after_id,` — One extra record tells us whether more remain after a full page.
- `uint64_t reaction_seq = p->data.sync.after_reaction_seq;` — Reaction changes follow once every message is out, so a client never hears about a reaction on a message it does not have yet.

## `messaging_api.h`
- `void hub_fan_out_raw(Hub *hub, int32_t channel_index, const ProtoFrameHeader *hdr,` — Delivers a pre-encoded frame directly to every synced member connection.
- `void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message);` — Delivers a stored message/reaction to every synced member connection.
- `ErrCode hub_persist_and_fan_out_message(Hub *hub, HubConn *sender, int32_t channel_index,` — Encodes once, checks per-user byte quota, appends to the mmap segment log, sends optional MESSAGE_ACK, and fans out zero-copy to synced channel members.
