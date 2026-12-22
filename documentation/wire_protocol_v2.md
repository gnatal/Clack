# Clack Wire Protocol v2 (Protocol v8 — Fixed-Header Binary Framing)

Wire Protocol v2 (`PROTO_VERSION = 8`) replaces the minimal 4-byte length prefix
used in v1–v7 with a **packed 24-byte little-endian fixed binary frame header**
read directly from power-of-two socket ring buffers, and adds **optimistic local
send** (`client_nonce` + asynchronous `PACKET_MESSAGE_ACK` reconciliation).

Implementation: `src/core/endian.h`, `src/core/ringbuf.h/.c`,
`src/net/protocol.h/.c`, `src/net/link.c`, `server/hub/hub_routes.c` (dispatch), `server/features/messaging/`.

---

## 1. Fixed 24-Byte Binary Frame Header

Every frame on the TCP stream (both handshake and encrypted session frames) is
prefixed by a 24-byte little-endian header:

| Offset | Size | Field | Type | Description |
| ---: | ---: | :--- | :--- | :--- |
| `0` | `4` | `payload_len` | `uint32_t` LE | Payload byte length (`1..CLACK_MAX_FRAME_SIZE`, where `CLACK_MAX_FRAME_SIZE = 65536`) |
| `4` | `1` | `opcode` | `uint8_t` | `PacketType` (`0x01..0x53`), or handshake opcode (`0x00` `HELLO`, `0xFE` `STREAM_HEADER`) |
| `5` | `1` | `flags` | `uint8_t` | Bitmask of `ProtoFrameFlags` |
| `6` | `2` | `reserved` | `uint16_t` LE | Must be `0`; non-zero values are rejected with `ERR_MALFORMED_PACKET` |
| `8` | `8` | `channel_id` | `uint64_t` LE | Routing channel ID (`0` for non-channel frames) |
| `16` | `8` | `message_id` | `uint64_t` LE | Authoritative server `message_id`, `client_nonce` on `SEND_TEXT`, or `0` |

### Frame Flags (`ProtoFrameFlags`)

| Bit | Value | Constant | Meaning |
| ---: | :---: | :--- | :--- |
| `0` | `0x01` | `PROTO_FLAG_E2EE` | Payload body carries end-to-end encrypted ciphertext (Parts 9–10) |
| `1` | `0x02` | `PROTO_FLAG_COMPRESSED` | Payload body is compressed prior to transport framing |
| `2` | `0x04` | `PROTO_FLAG_EPHEMERAL` | Transient frame not persisted to channel history |
| `3..7` | `0xF8` | — | Reserved; any non-zero unknown bit is rejected with `ERR_MALFORMED_PACKET` |

### Opcodes

* **Handshake (plaintext, before stream encryption):**
  * `0x00` (`PROTO_OP_HELLO`): Client/Hub X25519 ephemeral hello (`CLK1` + version `8` + keys/signature).
  * `0xFE` (`PROTO_OP_STREAM_HEADER`): `libsodium` `crypto_secretstream_xchacha20poly1305` header.
* **Client → Server (`0x01..0x13`):** All v7 packets; `0x04` (`PACKET_SEND_TEXT`) now carries an `8`-byte `client_nonce` before `text_len`:
  * `PACKET_SEND_TEXT`: `u64 channel_id, u64 client_nonce, u16 text_len, u8 text[text_len]`.
* **Server → Client (`0x41..0x53`):** All v7 packets plus:
  * `0x53` (`PACKET_MESSAGE_ACK`): `u64 channel_id, u64 client_nonce, u64 message_id, i64 sent_at_ms`.

---

## 2. Security & Alignment Invariants

1. **Integer Overflow Prevention:** `proto_frame_decode_header` and
   `proto_ringbuf_read_frame` validate `1 <= payload_len <= CLACK_MAX_FRAME_SIZE`
   *before* computing `PROTO_FRAME_HEADER_BYTES + payload_len` and *before*
   advancing the ring-buffer `head` pointer. Oversized or zero-length headers
   return `ERR_FRAME_TOO_LARGE` / `ERR_FRAME_EMPTY` immediately and drop the peer.
2. **Unaligned Memory Safety:** Headers are never decoded by casting `uint8_t *`
   pointers to packed C structs. All fields are read/written byte-by-byte through
   `clack_read_u16_le`, `clack_read_u32_le`, `clack_read_u64_le` and their write
   counterparts (`src/core/endian.h`).
3. **Header-to-Ciphertext Opcode Binding:** After `Link` decrypts a secure frame,
   it verifies `hdr.opcode == (uint8_t)packet.type` before dispatching to any
   handler, preventing outer routing opcode spoofing.

---

## 3. Optimistic Local Send & Nonce Reconciliation Rules

To eliminate perceived send latency without sacrificing server-authoritative
ordering:

1. **Client Send:** When the user submits text in `app_send_input`, the client
   generates a unique non-zero `uint64_t client_nonce` (monotonic counter seeded
   from CSPRNG at startup), sends `PACKET_SEND_TEXT(channel_id, client_nonce, text)`
   via `transport_send_text` (zero-malloc `SlabRing`), and immediately appends an
   optimistic entry to `MessageWindow` (`MSG_DELIVERY_PENDING`) with synthetic
   tail sort ID `MW_PENDING_ID_BASE + seq`.
2. **Server ACK:** Upon persisting the message in `hub_handle_send_text`, if
   `client_nonce != 0`, the hub immediately queues `PACKET_MESSAGE_ACK` to the
   sender's connection with the authoritative `(channel_id, client_nonce, message_id, sent_at_ms)`
   prior to fanning out `PACKET_MESSAGE` to all synced channel members.
3. **Client Reconciliation (`mw_reconcile_ack`):**
   * **ACK arrives before `PACKET_MESSAGE` (normal path):** The pending entry's
     ID is updated to `message_id`, its timestamp to `sent_at_ms`, its state to
     `MSG_DELIVERY_CONFIRMED`, and it is repositioned into exact sorted server-ID
     order (preserving its existing `ArenaSlice` strings with zero reallocation).
     When the broadcast `PACKET_MESSAGE` arrives right after, `mw_insert` sees
     `MW_DUPLICATE` after persisting to SQLite.
   * **`PACKET_MESSAGE` arrives before ACK (e.g. reconnect backfill):**
     `mw_reconcile_ack` sees `message_id` already present in `MessageWindow` and
     removes the duplicate pending placeholder cleanly.
   * **Send failure or disconnect before ACK:** `NET_EVT_SEND_FAILED` carrying
     `client_nonce` (or `NET_EVT_DISCONNECTED`) transitions the pending entry to
     `MSG_DELIVERY_FAILED` so the UI displays an unmistakable failure indicator.
