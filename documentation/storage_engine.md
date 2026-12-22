# Clack Storage Engine: Append-Only `mmap` Segment Logs & Zero-Copy Fan-Out

Part 8 moves `clack_server` message persistence and historical scrollback off the
SQLite hot path onto **append-only binary segment files** paired with an
**in-memory sparse index** (`message_id -> file_offset`), **`mmap` range reads**,
**IEEE CRC-32 tail recovery**, **zero-copy fan-out**, **`TCP_NODELAY`**, and
**per-user storage byte quotas**.

SQLite (`ServerDb`, schema v7) retains low-frequency control-plane metadata
(users, sessions, profiles, channels, memberships, emotes, reactions, blob
ownership/visibility), while every chat message flows exclusively through the
append-only segment log.

Implementation: `src/core/crc32.h/.c`, `server/storage/segment_log.h/.c`,
`src/core/ringbuf.h/.c`, `src/net/link.h/.c`, `server/hub/hub_loop.c`,
`server/hub/hub_routes.c` (dispatch), `server/features/messaging/`, `server/features/media/hub_blob.c`, `server/features/media/hub_emoji.c`,
`server/storage/server_db.c`, `server/main.c`.

---

## 1. On-Disk Segment File Layout

Messages are stored per channel in rolling append-only files inside `--seg-dir`
(mode `0700`, files mode `0600`, opened with `O_NOFOLLOW | O_CLOEXEC`):

```text
<seg-dir>/ch-<channel_id_hex16>-<segment_seq_hex08>.seg
```

Because filenames are derived solely from server-assigned numeric IDs (never user
input), path traversal is impossible. All multi-byte integers are little-endian
and read/written byte-by-byte through `src/core/endian.h` (zero unaligned struct
casts).

### 1.1 File Header (32 Bytes, Offset `0`)

| Offset | Size | Field | Type | Description |
| ---: | ---: | :--- | :--- | :--- |
| `0` | `4` | `magic` | `char[4]` | `"CSEG"` (`0x43, 0x53, 0x45, 0x47`) |
| `4` | `2` | `version` | `uint16_t` LE | Format version (`1`) |
| `6` | `2` | `flags` | `uint16_t` LE | Reserved (`0`) |
| `8` | `8` | `channel_id` | `uint64_t` LE | Owning channel ID (must match filename) |
| `16` | `4` | `segment_seq` | `uint32_t` LE | Zero-based rolling sequence number (`0, 1, 2, ...`, must match filename) |
| `20` | `8` | `reserved` | `uint32_t[2]` LE | Reserved (`0`) |
| `28` | `4` | `header_crc32` | `uint32_t` LE | IEEE 802.3 CRC-32 over header bytes `[0..27]` |

### 1.2 Record Format (Variable Length, Starting at Offset `32`)

Each record stores one **opaque binary frame** (`40 + payload_len` bytes total):

| Offset | Size | Field | Type | Description |
| ---: | ---: | :--- | :--- | :--- |
| `0` | `4` | `record_magic` | `uint32_t` LE | `0x52454331` (`"1CER"` / `"REC1"`) |
| `4` | `4` | `payload_len` | `uint32_t` LE | `1..CLACK_MAX_FRAME_SIZE` (`65536`) |
| `8` | `1` | `opcode` | `uint8_t` | `PacketType` (e.g. `0x45` `PACKET_MESSAGE`) |
| `9` | `1` | `frame_flags` | `uint8_t` | `ProtoFrameFlags` bitmask (`PROTO_FLAG_E2EE`, etc.) |
| `10` | `2` | `reserved` | `uint16_t` LE | Must be `0` |
| `12` | `8` | `message_id` | `uint64_t` LE | Strictly increasing server-assigned message ID |
| `20` | `8` | `author_id` | `uint64_t` LE | Author user ID (for per-user quota accounting on boot) |
| `28` | `8` | `timestamp_ms` | `int64_t` LE | Server UTC wall-clock timestamp |
| `36` | `payload_len` | `payload` | `uint8_t[]` | Opaque binary frame body (never parsed or inspected by `SegmentLog`) |
| `36 + payload_len` | `4` | `crc32` | `uint32_t` LE | IEEE 802.3 CRC-32 over bytes `[0 .. 36 + payload_len - 1]` |

**Content Agnosticism:** `SegmentLog` treats `payload` strictly as an opaque byte
slice and preserves `frame_flags` verbatim. When E2EE is enabled (Parts 9–10),
`clack_server` persists and fans out authenticated ciphertext frames without ever
inspecting message plaintext.

---

## 2. `mmap` Mapping, Segment Rotation & Sparse Index

### 2.1 Active Segment Growth & Rotation

* Active segments are mapped read-only (`PROT_READ, MAP_SHARED`) in page-aligned
  chunks (`64 KiB` doubling up to `--max-seg-bytes`, default `16 MiB`) via
  `ftruncate` + `mmap`.
* Every `seglog_append` assembles `[36-byte header | payload | 4-byte CRC-32]` in
  one pre-allocated `write_buf` (zero per-message heap allocations) and commits
  the entire record in a single `pwrite(fd, buf, rec_size, valid_bytes)` syscall.
  On POSIX unified buffer caches (macOS and Linux), `pwrite` updates the same
  kernel pages mapped by `MAP_SHARED`, making new records immediately visible
  through `mmap` without remapping.
* Once `valid_bytes + rec_size > max_segment_bytes`, the active segment is
  **sealed**: unmapped, trimmed with `ftruncate(fd, valid_bytes)`, `fsync`ed,
  remapped at its exact size, and `segment_seq + 1` is opened.

### 2.2 In-Memory Sparse Index (`message_id -> file_offset`)

* Every `SEGLOG_INDEX_STRIDE` (`16`) records within a segment, `SegmentLog`
  appends `{ uint64_t message_id; uint64_t file_offset; }` to that segment's
  sorted sparse index array.
* Memory footprint is `16 bytes / 16 messages = 1 byte per message` (~`1 MiB`
  for `1,000,000` stored messages).
* **Microsecond Historical Scrollback (`seglog_visit_after`):**
  1. Binary search `channels[]` by `channel_id` (`O(log C)`).
  2. Binary search `ch->segments[]` for the first segment with `max_msg_id > after_id` (`O(log S)`).
  3. Binary search `seg->index[]` for the last entry with `message_id <= after_id` (`O(log K)`).
  4. Walk at most `15` records in `mmap` memory to reach the first record `> after_id`,
     then stream consecutive `SegRecordView` slices directly out of the `mmap`
     region (zero copy, zero malloc, zero SQLite queries).
* **Reaction Validation (`seglog_has_message`):** Uses the same sparse-index
  binary search to verify `(channel_id, message_id)` existence in sub-microsecond
  time without querying SQLite.

---

## 3. Boot-Time Sparse Index Rebuild & CRC-32 Tail Recovery

On startup (`seglog_open`):

1. **Discovery & Ordering:** Scans `--seg-dir`, strictly parses `ch-<16 hex>-<8 hex>.seg`
   filenames, and sorts by `(channel_id ASC, segment_seq ASC)`.
2. **Header Verification:** Maps each regular file and checks magic `"CSEG"`,
   version `1`, reserved zeros, matching `(channel_id, segment_seq)`, and
   `header_crc32`. Any truncated (`< 32` bytes) or corrupt-header file (e.g.
   crash during segment creation) is unlinked and logged.
3. **Sequential CRC-32 Record Validation:** Starting at offset `32`, each record
   is checked for:
   * `record_magic == 0x52454331`,
   * `1 <= payload_len <= CLACK_MAX_FRAME_SIZE` and bounds within `file_size`,
   * `reserved == 0` and valid `frame_flags`,
   * strictly increasing `message_id > ch->last_msg_id`,
   * exact match between computed and stored IEEE CRC-32 over header + payload.
4. **Tail Truncation:**
   * **Preallocated zero tail (abrupt `SIGKILL` between appends):** When
     remaining bytes from `offset` to `file_size` are all `0x00`, the file is
     cleanly `ftruncate`d to `offset` and `fsync`ed (zero data loss).
   * **Torn or bit-corrupted tail record (crash mid-write):** Logs a warning
     with file path and offset, increments `recovered_truncations`, `ftruncate`s
     the segment to the last valid record boundary `offset`, and `fsync`s. Every
     committed record before the torn tail remains 100% intact.
5. **Single-Pass Boot Accounting:** As each valid record is verified, `seglog_open`
   simultaneously populates the segment's sparse index, updates `max_message_id`,
   and invokes `SegBootVisitor(author_id, record_bytes)` so `Hub` reconstructs
   every user's storage quota in the same pass.
6. **Legacy Upgrade Compatibility:** If a pre-Part-8 SQLite database contains
   rows in `messages` while the segment directory is empty, `hub_create`
   migrates them once into `SegmentLog` on boot and advances `next_message_id`
   past the legacy maximum.

---

## 4. Zero-Copy Fan-Out & Socket Tuning

### 4.1 Single-Encode, Zero-Allocation Broadcast

* `Hub` allocates one reusable `fanout_buf` (`PROTO_MAX_PACKET_BYTES`) at
  startup.
* When `SEND_TEXT` or `SEND_ATTACHMENT` arrives:
  1. The outbound `PACKET_MESSAGE` payload is encoded **once** into `fanout_buf`.
  2. Per-user byte quota is checked before writing a single byte to disk.
  3. `fanout_buf` is appended directly to `SegmentLog`.
  4. `hub_fan_out_raw` iterates synced online channel members and calls
     `link_send_raw_frame(conn->link, &hdr, payload)`, encrypting directly from
     `fanout_buf` into each recipient's TX `RingBuf` contiguous write span
     without re-encoding the packet or calling `malloc`.
* During `SYNC` scrollback, `hub_sync_seg_visit` passes the `mmap` `SegRecordView.payload`
  directly to `link_send_raw_frame`—streaming historical frames straight from
  kernel page cache into `crypto_secretstream_push` → TX `RingBuf`.
* `link_flush` uses scatter-gather `sendmsg()` (`ringbuf_read_spans`) to flush
  wrapped TX ring buffers in a single syscall with `MSG_NOSIGNAL` / `SO_NOSIGPIPE`.

### 4.2 `TCP_NODELAY`

* `link_configure_socket` enables `TCP_NODELAY = 1` on every client and accepted
  server TCP socket (verified via `link_socket_has_nodelay`).
* `hub_open_listener` also enables `TCP_NODELAY = 1` on the listening socket and
  raises the listen backlog to `512` (with `RLIMIT_NOFILE` raised to `4096` on
  startup in `server/main.c` for high-concurrency macOS/Linux hosts).

---

## 5. Security: Storage DoS Mitigation

To prevent a malicious user from exhausting VPS disk space with large messages
or encrypted blobs:

1. **Token-Bucket Rate Limiting:** Every user's `TokenBucket` (`server/hub/rate_limit.c`)
   is checked *before* any disk write (`SEND_TEXT`, `SEND_ATTACHMENT`, `BLOB_PUT`).
2. **Per-User Byte Quotas (`--user-byte-quota`, default `100 MiB`):**
   * Tracked per `HubUser` as `stored_bytes` (segment records + owned blobs)
     plus `pending_upload_bytes` (active in-flight blob uploads across up to 2
     concurrent data connections).
   * Checked with overflow-safe subtraction (`add_bytes <= quota - used`) **prior
     to** `seglog_append` and **prior to** `blob_writer_begin`. Over-quota
     requests return `PROTO_ERR_LIMIT_REACHED` without writing a single byte to
     disk.
   * Reconstructed on every boot from `SegmentLog` (`author_id` records) and
     SQLite (`blob_owners` sizes), so restarting the server never resets an
     attacker's quota.

---

## 6. Measured Results (macOS Apple Silicon, Loopback)

All benchmarks and tests pass under both **Debug (`-O0 -g -fsanitize=address,undefined`)**
and **Release (`-O2 -fstack-protector-strong`)**:

| Benchmark / Verification | Target | Release (`-O2`) | Debug (`ASan + UBSan`) |
| :--- | :--- | :--- | :--- |
| **250 concurrent clients × 20 active channels (`10,360` encrypted fan-out deliveries)** | `p99 < 5 ms` | `p50 = 1.412 ms`, `p95 = 3.638 ms`, **`p99 = 4.331 ms`**, `max = 4.713 ms` | `p50 = 1.906 ms`, `p95 = 3.139 ms`, `p99 = 5.232 ms`, `max = 5.531 ms` |
| **Historical `mmap` scrollback (`256` messages over `10,000`-msg channel)** | Microseconds | **`1.35 µs`** avg (`~5.3 ns/msg`) | `43.43 µs` avg |
| **`SIGKILL` mid-burst crash recovery (`clack_server` + torn tail injection)** | 0 corrupted/lost ACKed msgs | 100% of ACKed messages recovered in strict order; torn tail truncated via CRC-32 | 100% passed, zero leaks/UB |
| **Per-user byte quota enforcement** | Reject before disk append | 0 bytes written past quota; quota preserved across reboot | 100% passed |
| **`TCP_NODELAY` verification** | Enabled client + server | Confirmed via `getsockopt(IPPROTO_TCP, TCP_NODELAY)` | 100% passed |
