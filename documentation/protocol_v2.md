# Clack Wire Protocol v2 (client ↔ hub)

v2 replaces the Part 1 peer-to-peer protocol ([`protocol_v1.md`](protocol_v1.md),
now superseded). Every client keeps one encrypted TCP connection to the hub
(see [`server_architecture.md`](server_architecture.md)).

Implementation: `src/net/protocol.c` (pure encoding and decoding, unit-tested
and shared by both sides), `src/net/link.c` (framing, handshake, encryption),
`src/net/transport.c` (client thread) and `server/hub/hub_routes.c` (dispatch), `server/features/messaging/` (hub).

All integers are **unsigned big-endian** unless stated otherwise. Every byte
received is treated as hostile and is validated before it is used.

## 1. Framing and handshake (unchanged from v1 except the version)

* **Frames:** `u32 length` (1–65536, checked before the body is buffered),
  then `length` bytes. The RX buffer has a fixed size.
* **HELLO** (plaintext, 37 bytes): `"CLK1"`, `version = 2`, then a 32-byte
  ephemeral X25519 key (`crypto_kx`). A peer still on version 1 is refused
  with `ERR_UNSUPPORTED_VERSION`.
* **HEADER** (plaintext, 24 bytes): each side's
  `crypto_secretstream_xchacha20poly1305` header. The client uses the `kx`
  *client* role and the hub the *server* role.
* The handshake must finish within **10 s**.
* **Safety code:** `BLAKE2b-96("clack-safety-v1" || client_pk || server_pk)`,
  shown in the channel header. Users can compare it with the hub operator to
  detect a man-in-the-middle. Long-term hub identity keys come in Part 5.

After the handshake, every frame is one secretstream message whose plaintext
is a **packet**: `u8 type` followed by its body. The body must be consumed
exactly: trailing bytes are `ERR_MALFORMED_PACKET`.

## 2. Field types

| Notation | Encoding | Rules |
| -------- | -------- | ----- |
| `id` | `u64` | Non-zero (0 means "none" and is rejected) |
| `bool` | `u8` | Exactly 0 or 1 |
| `user_name` | `u8 len` + bytes | 1–32 bytes of `[A-Za-z0-9._-]` |
| `channel_name` | `u8 len` + bytes | 1–32 bytes of `[a-z0-9_-]` |
| `token` | `bool has_token` [+ 32 bytes] | Present only if `has_token = 1` |
| `text` | `u16 len` + bytes | 1–8192 bytes, strict UTF-8; `\n` and `\t` are the only control characters allowed. Invalid UTF-8 is `ERR_INVALID_UTF8` |
| `time_ms` | `u64` (signed in memory) | Unix time in ms from the **hub's** clock |

Names are ASCII-only on purpose. Unicode look-alikes (`аlice` with a
Cyrillic `а`) cannot impersonate other users.

## 3. Packets

Each side accepts only the packets meant for it. A client sending a hub
packet, or the other way round, is `ERR_MALFORMED_PACKET`.

### 3.1 Client → hub

| Type | Name | Body | Notes |
| ---: | ---- | ---- | ----- |
| `0x01` | `AUTH` | `user_name`, `token` | Must be the first packet and sent exactly once |
| `0x02` | `CREATE_CHANNEL` | `channel_name` | The creator joins automatically |
| `0x03` | `INVITE` | `id channel`, `user_name` | The inviter must be a member |
| `0x04` | `SEND_TEXT` | `id channel`, `text` | The sender must be a member |
| `0x05` | `SYNC` | `id channel`, `u64 after_id` | `after_id` may be 0 (from the beginning) |

### 3.2 Hub → client

| Type | Name | Body | Notes |
| ---: | ---- | ---- | ----- |
| `0x41` | `WELCOME` | `id user`, `token` | A token is included only on registration: store it |
| `0x42` | `USER` | `id user`, `bool is_online`, `user_name` | Directory entry and presence updates |
| `0x43` | `CHANNEL` | `id channel`, `channel_name` | "You are a member of this channel" (bootstrap, create, invite) |
| `0x44` | `MEMBER` | `id channel`, `id user` | A membership in one of your channels |
| `0x45` | `MESSAGE` | `id message`, `id channel`, `id author`, `time_ms sent_at`, `text` | Live or backfill. Your own messages are echoed back too |
| `0x46` | `SYNC_DONE` | `id channel`, `u64 up_to_id`, `bool has_more` | Ends one SYNC page |
| `0x47` | `ERROR` | `u8 code`, `u64 channel` (0 = none) | A request was refused (§5) |

## 4. Session flow

```
client                                          hub
──────                                          ───
HELLO, HEADER  ◀──────────────────────────────▶ HELLO, HEADER
AUTH(name, token?) ───────────────────────────▶
               ◀────────────────────────────── WELCOME(user_id, new token?)
               ◀────────────────────────────── USER × n, CHANNEL × k, MEMBER × m
SYNC(ch, last_id) for each CHANNEL ───────────▶
               ◀────────────────────────────── MESSAGE × ≤256 (id > last_id, ascending)
               ◀────────────────────────────── SYNC_DONE(ch, up_to, has_more)
SYNC(ch, up_to) while has_more ───────────────▶   …
               ◀────────────────────────────── live MESSAGE for ch from now on
SEND_TEXT(ch, text) ──────────────────────────▶   store, assign id
               ◀────────────────────────────── MESSAGE (echo, to every member)
```

### Ordering rules (what clients may rely on)

1. Message ids increase strictly with the hub's processing order and are
   never reused.
2. **Per channel, a connection receives strictly increasing ids.** Live
   messages are held back until that connection's SYNC for the channel has
   finished (`has_more = 0`).
3. A client must keep **at most one SYNC per channel in flight** and should
   drop any `MESSAGE` with `id <= last stored id` for its channel.
4. Sent messages are not shown until the hub echoes them back. The echo
   carries the hub's id and timestamp, so every client renders the same order.

## 5. Errors

| Code | Name | Sent when | Client `ErrCode` |
| ---: | ---- | --------- | ---------------- |
| 1 | `NAME_TAKEN` | AUTH without a token for a registered name | `ERR_NAME_TAKEN` |
| 2 | `AUTH_FAILED` | Wrong token, or a token for an unknown name | `ERR_AUTH_FAILED` |
| 3 | `FORBIDDEN` | Not a member, **or** the channel does not exist (same reply on purpose) | `ERR_FORBIDDEN` |
| 4 | `NO_SUCH_USER` | INVITE names an unknown user | `ERR_NOT_FOUND` |
| 5 | `CHANNEL_EXISTS` | CREATE_CHANNEL with a taken name | `ERR_ALREADY_EXISTS` |
| 6 | `RATE_LIMITED` | The user's token bucket is empty | `ERR_RATE_LIMITED` |
| 7 | `LIMIT_REACHED` | Hub capacity (users, channels) | `ERR_LIMIT_REACHED` |

An `ERROR` received before `WELCOME` (`NAME_TAKEN`, `AUTH_FAILED`) makes the
client close the connection and stop reconnecting: retrying with the same
credentials cannot succeed.

Protocol violations (bad framing, bad UTF-8, unknown type, a packet before
AUTH, a second AUTH) close the connection **without** an `ERROR` reply, as in
v1.

## 6. Size bound

The largest packet is `MESSAGE`: 1 + 4×8 + 2 + 8192 = 8227 bytes of
plaintext (`PROTO_MAX_PACKET_BYTES`), plus 17 bytes of secretstream overhead.
That is far below the 65,536-byte frame cap.
