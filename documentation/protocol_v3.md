# Clack Wire Protocol v3 (attachments)

v3 extends [`protocol_v2.md`](protocol_v2.md) with file attachments. Anything
not mentioned here (framing, handshake, encryption, field types, the v2
packets) is unchanged; only the version byte is now `3`. v2 peers are
refused with `ERR_UNSUPPORTED_VERSION`, since they cannot parse the new
packets and fields.

Implementation: `src/net/protocol.c` (encoding and decoding),
`src/net/transfer.c` (client data link), `server/features/media/hub_blob.c` and
`server/storage/blob_store.c` (hub).

## 1. Two connections per user

| Connection | AUTH `purpose` | Carries | Counts for presence |
| ---------- | -------------- | ------- | ------------------- |
| Chat link | `0` (CHAT) | Every v2 packet, `SEND_ATTACHMENT` | Yes |
| Data link | `1` (DATA) | `BLOB_*` packets only | No |

`AUTH` gains one trailing byte, `u8 purpose`; any other value is malformed.

A data link must present the session token the chat link received. It
never registers a new account. The hub answers `WELCOME` without a token,
and allows at most **2 data links per user**. A chat packet on a data link,
or a `BLOB_*` packet on a chat link, is `ERR_MALFORMED_PACKET` and closes
the connection.

Each data link runs at most **one upload and one download at a time**.
Anything more gets `BLOB_ERROR BUSY`.

## 2. New field types

| Notation | Encoding | Rules |
| -------- | -------- | ----- |
| `sha256` | 32 bytes | SHA-256 of the whole file: its name on the hub and in caches |
| `caption` | `u16 len` + bytes | Like `text` but may be empty (0–8192 bytes) |
| `chunk` | `u16 len` + bytes | 1–32768 bytes (`PROTO_BLOB_CHUNK_BYTES`) |
| `attachment` | see below | Validated as a whole |

`attachment`:

| Field | Encoding | Rules |
| ----- | -------- | ----- |
| `sha256` | 32 bytes | |
| `size` | `u64` | 1 – 26 214 400 (25 MiB, `ATTACH_MAX_BYTES`) |
| `kind` | `u8` | 0 file, 1 image, 2 audio, 3 video |
| `width`, `height` | `u16`, `u16` | ≤ 16384; 0 = unknown. Layout hints only; real dimensions are re-checked when decoding |
| `duration_ms` | `u32` | ≤ 24 h; 0 = unknown |
| `name` | `u8 len` + bytes | 1–128 bytes, strict UTF-8, no control characters, no `/` or `\`, not `.` or `..`. Display only: never used as a path |

## 3. New and changed packets

### 3.1 Client → hub

| Type | Name | Link | Body |
| ---: | ---- | ---- | ---- |
| `0x01` | `AUTH` | both | `user_name`, `token`, **`u8 purpose`** |
| `0x06` | `SEND_ATTACHMENT` | chat | `id channel`, `caption`, `attachment` |
| `0x07` | `BLOB_PUT` | data | `sha256`, `u64 size` (1–25 MiB) |
| `0x08` | `BLOB_CHUNK` | data | `sha256`, `u64 offset`, `chunk` (offset < size, `offset + len ≤ size`) |
| `0x09` | `BLOB_GET` | data | `sha256` |

### 3.2 Hub → client

| Type | Name | Link | Body |
| ---: | ---- | ---- | ---- |
| `0x45` | `MESSAGE` | chat | v2 body (text may now be empty), then **`bool has_attachment`** [+ `attachment`]. Text may be empty only when an attachment is present |
| `0x48` | `BLOB_PUT_READY` | data | `sha256`, `bool need_data` |
| `0x49` | `BLOB_PUT_DONE` | data | `sha256` |
| `0x4A` | `BLOB_DATA` | data | `sha256`, `u64 total`, `u64 offset`, `chunk` (`offset + len ≤ total`) |
| `0x4B` | `BLOB_ERROR` | data | `sha256`, `u8 code` |

### 3.3 New error codes

| Code | Name | Meaning |
| ---: | ---- | ------- |
| 8 | `BLOB_INVALID` | Digest or size mismatch, chunk out of order |
| 9 | `TOO_LARGE` | Over 25 MiB |
| 10 | `BUSY` | A transfer of that kind is already running on this link |
| 11 | `NO_SUCH_BLOB` | Unknown blob **or** one you may not see (same reply, so blob existence does not leak) |

## 4. Upload

```
client (data link)                 hub
BLOB_PUT sha, size        ──►      rate limit; size cap
                          ◄──      BLOB_PUT_READY sha, need_data
BLOB_CHUNK sha, 0, …      ──►      (only if need_data) offsets must be contiguous;
BLOB_CHUNK sha, 32768, …  ──►      bytes are hashed while they are written to a temp file
…                         ◄──      BLOB_PUT_DONE sha   (digest and size verified,
                                   fsync, rename to <blob-dir>/<hex>)
client (chat link)
SEND_ATTACHMENT ch, caption, att ──►  member? rate limit? does this user own
                                      sha with exactly att.size bytes?
                          ◄──      MESSAGE … has_attachment=1 (to every member)
```

* **Proof of possession.** The hub keeps a `blob_owners` table, and a user
  may only post a blob they uploaded themselves.
  * `need_data = 0` is returned only when *this user* has already uploaded
    the blob and the hub still stores it.
  * Knowing a digest is not enough to post someone else's file or to learn
    whether it exists.
* A mismatched digest or size gets `BLOB_ERROR BLOB_INVALID`. The temp file
  is deleted, and stale temp files are swept on hub start.
* The client sends the next chunk only while its TX buffer has room. It
  never queues the whole file.

## 5. Download

```
BLOB_GET sha        ──►  visible? (the requester uploaded it, OR it was posted in a
                          channel the requester is a member of)
                    ◄──  BLOB_DATA sha, total, 0, …       (sent while the TX buffer
                    ◄──  BLOB_DATA sha, total, 32768, …    has room for a full packet)
                    ◄──  … or BLOB_ERROR NO_SUCH_BLOB
```

The client checks:

* every chunk's offset equals the bytes received so far;
* `total` equals the size in the message it is fetching for;
* the transfer ends exactly at `total`.

The bytes are then handed to a worker, which hashes them. **Nothing is
cached or decoded unless the digest matches** (`ERR_INTEGRITY`). A
compromised or buggy hub cannot substitute content.

## 6. Limits summary

| Limit | Value |
| ----- | ----- |
| File size | 25 MiB |
| Chunk payload | 32 KiB (largest packet: `BLOB_DATA`, 32 827 bytes) |
| Data links per user | 2 |
| Concurrent transfers per data link | 1 upload + 1 download |
| Client queue | 4 uploads, 32 downloads |
| Data link idle close | 15 s |
| Client retries per transfer | 3 |
