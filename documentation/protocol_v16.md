# Wire Protocol v16 (Part 18)

`PROTO_VERSION = 16`. Builds on [protocol_v15.md](protocol_v15.md) with multi-attachment E2EE messages, resumable chunked blob uploads with storage quota reporting, and paginated full-history backfill across all joined channels.

All wire integers are big-endian (inner E2EE payloads remain little-endian, matching v1/v2). Every length and count is bounds-checked before allocation.

---

## 1. Multi-Attachment E2EE Messages (`1..10` Attachments + Caption)

### 1.1 Inner E2EE Payload v3 (`src/crypto/e2ee.c`)

When a message carries `2..10` attachments (`ATTACH_MAX_PER_MESSAGE = 10`), `e2ee_payload_encode_v2` emits inner payload version `3` (`E2EE_PAYLOAD_VERSION_V3`). Single-attachment and text-only posts continue to emit version `2`, and `e2ee_dm_payload_decode` accepts versions `1`, `2`, and `3`.

```text
version         : u8    = 3
msg_kind        : u8    = E2EE_MSG_POST (0)
flags           : u8    = bit 0: ATT (must be 1), bit 1: BCAST
parent_id       : u64le (0 = top-level, >0 = thread reply)
target_msg_id   : u64le (must be 0 for POST)
text_len        : u16le (0..8192, optional caption)
text            : [text_len] UTF-8 bytes
att_count       : u8    (1..10)
attachments     : [att_count] × AttachmentInner (each 146 + name_len bytes)
```

Maximum inner payload size is `22 + 8192 + 10 × 274 = 10,954` bytes, fitting inside `PROTO_MAX_E2EE_BYTES` (`16,384` bytes).

### 1.2 Outer `PACKET_SEND_E2EE` (`0x15`) & `PACKET_E2EE_MESSAGE` (`0x55`)

When `has_blob == 1` and a message carries `2..10` attachments (`extra_blob_count` in `1..9`), the optional multi-blob tail is appended **after** `ciphertext` so existing v15 single-attachment `segment_log` records remain bit-for-bit compatible:

```text
(only present when has_blob == 1 and extra_blob_count > 0)
extra_blob_count : u8    (1..9)
repeat extra_blob_count times:
  sha256         : [32]  ciphertext SHA-256 digest
  size           : u64   (1..ATTACH_MAX_BYTES)
```

On `PACKET_SEND_E2EE`, the hub checks `sdb_blob_owned` for the primary blob and every extra blob before persisting to `segment_log`, and records channel visibility via `sdb_record_channel_blob` for all of them.

---

## 2. Resumable Chunked Blob Uploads & Quota Reporting

### 2.1 `PACKET_BLOB_PUT` (`0x07`, Client → Server, Data Link)

```text
sha256        : [32]  SHA-256 of the complete blob
size          : u64   total size (1..ATTACH_MAX_BYTES)
resume_offset : u64   client's last sent byte offset (0 <= resume_offset < size)
```

### 2.2 `PACKET_BLOB_PUT_READY` (`0x48`, Server → Client, Data Link)

```text
sha256            : [32]
need_data         : u8    (0 = already owned & stored; 1 = send chunks)
resume_offset     : u64   authoritative byte offset hub expects next (0 when !need_data)
quota_used_bytes  : u64   user's current stored bytes on this hub
quota_limit_bytes : u64   user's configured byte quota (0 = unlimited)
```

### 2.3 Security Model (`server/storage/blob_store.c`, `server/features/media/hub_blob.c`)

- Partial uploads are stored per `(owner_user_id, sha256)` under `part-<owner_id>-<hex>` so two users uploading the same blob never share partial state (preserving per-user proof of possession).
- On unexpected data-link disconnect, `hub_conn_release_transfers` calls `blob_writer_suspend` to preserve the partial file on disk.
- On reconnect, `blob_writer_begin_resumable` reads and hashes the entire existing prefix into a fresh SHA-256 context and reports the verified byte length as `resume_offset`.
- On completion, `blob_writer_finish` verifies `written == size` and that the full SHA-256 across all resumed chunks matches `sha256` before atomic `fsync` + `rename`. Any mid-session tampering fails with `ERR_INTEGRITY` (`PROTO_ERR_BLOB_INVALID`) and deletes the partial file.

---

## 3. Paginated Full-History Backfill

Used by **"Index All History"** to populate the client's encrypted local SQLite FTS5 index across all joined channels without blocking live chat.

### 3.1 `PACKET_BACKFILL_ALL` (`0x35`, Client → Server)

```text
cursor_channel_id : u64   (0 = start from first joined channel)
cursor_after_id   : u64   (0 = from first message in cursor_channel_id)
max_messages      : u32   (1..PROTO_BACKFILL_MAX_MESSAGES = 200)
```

The hub streams up to `max_messages` (also bounded by `hub_sync_budget`) of `PACKET_MESSAGE` / `PACKET_E2EE_MESSAGE` frames from `segment_log` (skipping redacted tombstones), followed by:

### 3.2 `PACKET_BACKFILL_DONE` (`0x63`, Server → Client)

```text
next_channel_id : u64   (0 when !has_more)
next_after_id   : u64   (0 when advancing to a new channel or !has_more)
has_more        : u8    (0 or 1)
channels_done   : u32   (<= total_channels)
total_channels  : u32
```
