# Wire Protocol v11 (`PROTO_VERSION = 11`) — Threads, Edits & Deletions

Protocol v11 extends Clack's zero-knowledge E2EE messaging layer (`PACKET_SEND_E2EE` and `PACKET_E2EE_MESSAGE`) with single-level threads, `"Also send to #channel"` broadcasts, author-only message editing, and deletion tombstones with hub-side ciphertext redaction and local FTS5 purging.

---

## 1. Zero-Knowledge Hub Invariant

The hub **never** sees message plaintext, edited body text, thread reply content, link URLs, or Markdown markup. It stores only minimal numeric routing and authorization metadata in `server_db` (`SDB_SCHEMA_VERSION = 10`, table `message_meta`):

| Column | Type | Purpose |
| --- | --- | --- |
| `message_id` | `INTEGER PRIMARY KEY` | Monotonic hub-assigned message ID |
| `channel_id` | `INTEGER NOT NULL` | Channel or DM identifier |
| `author_id` | `INTEGER NOT NULL` | Authenticated sender (enforces edit/delete ownership) |
| `msg_kind` | `INTEGER NOT NULL` | `0 = POST`, `1 = EDIT`, `2 = DELETE` |
| `parent_id` | `INTEGER NOT NULL` | `0` for top-level posts; root `message_id` for replies |
| `target_message_id` | `INTEGER NOT NULL` | Target post ID for `EDIT` / `DELETE` |
| `broadcast_to_channel` | `INTEGER NOT NULL` | `1` when a thread reply is also shown in `#channel` |
| `reply_count` | `INTEGER NOT NULL` | Active (non-deleted) reply count for root posts |
| `last_reply_at_ms` | `INTEGER NOT NULL` | Latest reply timestamp (ms) |
| `edited_at_ms` | `INTEGER NOT NULL` | Latest edit timestamp (ms, `0` if never edited) |
| `deleted` | `INTEGER NOT NULL` | `1` once deleted by its author |

---

## 2. Wire Packet Extensions (`src/net/protocol.h`)

`PROTO_VERSION` is bumped to `11`. Both `PACKET_SEND_E2EE` (`0x44`) and `PACKET_E2EE_MESSAGE` (`0x45`) include four additional metadata fields in little-endian wire order before the ciphertext blob:

- `msg_kind` (`uint8_t`): `PROTO_MSG_POST = 0`, `PROTO_MSG_EDIT = 1`, `PROTO_MSG_DELETE = 2`
- `broadcast_to_channel` (`uint8_t`): `0` or `1` (valid only when `msg_kind == POST` and `parent_id != 0`)
- `parent_id` (`uint64_t`): `0` for top-level posts; non-zero root message ID for thread replies (must be `0` for `EDIT`/`DELETE`)
- `target_message_id` (`uint64_t`): `0` for `POST`; non-zero target message ID for `EDIT`/`DELETE`

Semantic validation rejects malformed combinations at decode time (`ERR_MALFORMED_PACKET`) before packets reach hub or client handlers.

---

## 3. E2EE Inner Payload v2 & AEAD AAD Binding

### Inner Payload (`E2EE_PAYLOAD_VERSION_V2 = 2`)

Both 1:1 DM envelopes (`src/crypto/e2ee.c`) and Sender Keys group envelopes (`src/crypto/sender_keys.c`) carry an authenticated inner payload encoded by `e2ee_payload_encode_v2` and decoded by `e2ee_dm_payload_decode` (backwards-compatible with v1 `POST` payloads):

```
[version: 1B = 2]
[kind: 1B (0=POST, 1=EDIT, 2=DELETE)]
[flags: 1B (bit0=has_attachment, bit1=broadcast_to_channel)]
[parent_id: 8B LE]
[target_message_id: 8B LE]
[text_len: 2B LE]
[text: text_len bytes UTF-8]
[optional attachment descriptor if has_attachment]
```

### Cryptographic AAD Binding

To prevent a malicious hub or peer from replaying a `POST` ciphertext as an `EDIT`, re-targeting an `EDIT` or `DELETE` to another message, or forging another user's action:

- **1:1 DM v2 envelope (`E2EE_ENVELOPE_VERSION_V2 = 2`, 106-byte header):**
  - Domain-separated AEAD AAD (`e2ee_aad_v2_build`):
    `"clack-dm-v2" || channel_id || author_id || msg_id || ts_ms || kind || target_message_id`
  - Signed with the sender's Ed25519 identity key over `BLAKE2b-512("clack-dm-sig-v2" || AAD || nonce || ciphertext)`.
- **Group Sender Keys v2 envelope (`SK_ENVELOPE_VERSION_V2 = 0x11`, 122-byte header):**
  - Domain-separated AEAD AAD (`sk_aad_v2_build`):
    `"clack-grp-v2" || channel_id || author_id || epoch || iteration || msg_id || ts_ms || kind || target_message_id`
  - Signed with the sender's Ed25519 identity key over `BLAKE2b-512("clack-grp-sig-v2" || AAD || nonce || ciphertext)`.

---

## 4. Author-Only Enforcement & Ciphertext Redaction

1. **Hub enforcement (`server/hub/hub_routes.c` (dispatch), `server/features/messaging/`):**
   - For `POST` with `parent_id != 0`, the hub verifies that `parent_id` exists in the same channel, is a top-level post (`parent_id == 0`, enforcing single-level threads), and is not deleted.
   - For `EDIT` and `DELETE`, the hub verifies `target_message_id` exists in the same channel as a non-deleted `POST` whose `author_id == sender->user_id`. Any non-author attempt is rejected with `PROTO_ERR_FORBIDDEN`.
   - On `DELETE`, `sdb_mark_message_deleted` marks the target deleted and decrements its parent's `reply_count` if it was a reply.
   - During `PACKET_SYNC` backfill (`hub_sync_seg_visit`), the hub checks `sdb_record_is_redacted` and **skips** serving the old ciphertext of deleted `POST`s and any `EDIT`s targeting a deleted `POST`, while still delivering the `DELETE` tombstone event.
2. **Client enforcement (`src/ui/app/account/app_e2ee.c`, `src/db/db.c`):**
   - Clients decrypt `EDIT` / `DELETE` envelopes passing the wire `msg_kind`, `target_message_id`, and `author_id` into `e2ee_dm_open_v2` / `sk_group_open_v2`, then verify the decrypted inner `payload.kind` and `payload.target_message_id` match.
   - Local encrypted SQLite (`DB_SCHEMA_VERSION = 9`) enforces `WHERE id = ? AND author_id = ? AND is_deleted = 0` in `db_edit_message` and `db_delete_message`.
   - `db_edit_message` updates `messages.body` and `edited_at_ms`; SQLite `AFTER UPDATE` triggers immediately replace the `messages_fts` (FTS5) entry so old words are no longer searchable.
   - `db_delete_message` clears `body = ''`, clears attachment columns, sets `is_deleted = 1`, decrements the parent's `reply_count`, and immediately purges the row from `messages_fts`.

---

## 5. Persistent Drafts & Offline Compose Queue

Encrypted local SQLite (`DB_SCHEMA_VERSION = 9`) adds two tables protected by the existing `crypt_vfs` page cipher:

- `drafts(channel_id, parent_id, body, updated_at_ms)` — stores one draft per channel (`parent_id = 0`) and per thread (`parent_id = root_id`), saved automatically on edits/switches/shutdown and restored on launch.
- `pending_outbox(id AUTOINCREMENT, channel_id, parent_id, broadcast_to_channel, msg_kind, target_message_id, client_nonce, body, created_at_ms)` — stores messages/replies/edits/deletes composed while disconnected, rendered in the UI as `MSG_DELIVERY_QUEUED` (`Sending when reconnected...`), and flushed deterministically in FIFO `id ASC` order once the channel finishes syncing after reconnect.
