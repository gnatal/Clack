# Wire Protocol v13 (`PROTO_VERSION = 13`): Pins, Typing, Read Cursors & Permalinks

Protocol v13 is the wire half of Part 14A (workflow and productivity). It adds four packets:

- **`PIN_SET`** and **`PIN_UPDATE`**: pinned messages, stored on the hub with a per-channel cap.
- **`TYPING`**: an ephemeral typing indicator. It is relayed to online members and never stored.
- **`READ_CURSOR`**: a per-user, per-channel read watermark. It syncs across a user's devices and drives opt-in read receipts.

It also defines the `clack://` **message permalink** format. Permalinks are a client-side feature and never travel to the hub.

The zero-knowledge invariant is unchanged. None of these packets carries message content, keys or anything derived from them; a pin references a message only by id.

The 24-byte frame header is little-endian. Packet bodies are big-endian, as in every earlier version. Every decoder rejects truncated bodies, trailing bytes, zero ids where an id is required, booleans other than `0`/`1`, and timestamps above `INT64_MAX`.

---

## 1. New packets

### Client → hub (chat session, signed in)

| Code | Name | Body | Notes |
| --- | --- | --- | --- |
| `0x1C` | `PIN_SET` | `u64 channel_id`, `u64 message_id`, `u8 is_pinned` | Both ids ≠ 0. Uses the user's general rate bucket. |
| `0x1D` | `TYPING` | `u64 channel_id` | The frame always carries `PROTO_FLAG_EPHEMERAL`. |
| `0x1E` | `READ_CURSOR` | `u64 channel_id`, `u64 last_read_message_id`, `u8 share_receipt` | `last_read_message_id` may be `0` ("nothing read"). `share_receipt` is the opt-in read-receipts preference. |

### Hub → client

| Code | Name | Body |
| --- | --- | --- |
| `0x5B` | `PIN_UPDATE` | `u64 channel_id`, `u64 message_id`, `u64 pinned_by`, `i64 pinned_at_ms`, `u8 is_pinned` |
| `0x1D` | `TYPING` | `u64 channel_id`, `u64 user_id` |
| `0x1E` | `READ_CURSOR` | `u64 channel_id`, `u64 last_read_message_id`, `u64 user_id`, `i64 read_at_ms` |

`TYPING` and `READ_CURSOR` are the first opcodes in the client range (`0x01..0x3F`) that are also valid hub → client. Each direction has its own body layout, and a body in the wrong direction's layout fails to decode (it is too short or too long). `proto_packet_encode` picks the hub → client layout when `user_id ≠ 0`.

The frame header routes `PIN_SET`/`PIN_UPDATE` by `channel_id` and `message_id`, `TYPING` by `channel_id`, and `READ_CURSOR` by `channel_id` with the watermark in the `message_id` field.

---

## 2. Hub rules

Every packet is checked against the sender's **channel membership** first. A non-member gets the same answer whether or not the channel exists.

### Pins

| Check | Result on failure |
| --- | --- |
| Sender is a member of `channel_id`. | `ERROR(FORBIDDEN)` |
| (pin only) The message exists in the segment log in that channel, is a post (not an edit, delete or reaction record) and is not deleted. | `ERROR(FORBIDDEN)` |
| (pin only) The channel has fewer than `HUB_MAX_PINS_PER_CHANNEL` (100) pins. | `ERROR(LIMIT_REACHED)` |

Any member may pin or unpin. Pinning an already pinned message, or unpinning one that is not pinned, changes nothing and fans nothing out. A real change is sent as `PIN_UPDATE` to every member's chat connections.

Pins are stored in the hub SQLite table `pins(channel_id, message_id, pinned_by, pinned_at_ms)` (schema v12, `WITHOUT ROWID`, primary key `(channel_id, message_id)`). All access uses prepared statements. `pinned_at_ms` comes from the hub clock.

### Typing

- Non-members are **dropped silently**. An error reply would only amplify a flood.
- Each connection may relay at most **one `TYPING` per `HUB_TYPING_INTERVAL_MS` (2 s)**. Extra packets are dropped silently.
- A relayed `TYPING` goes only to the chat connections of *other* users in the channel, never back to the sender's own devices.
- `TYPING` is **never persisted**. It is not written to the segment log or SQLite, it takes no message id and it is not replayed on reconnect.

### Read cursors

| Check | Result on failure |
| --- | --- |
| Sender is a member of `channel_id`. | `ERROR(FORBIDDEN)` |
| `last_read_message_id` ≤ the highest message id the hub has issued. | `ERROR(FORBIDDEN)` |
| Per-connection token bucket (burst `HUB_READ_CURSOR_BURST` 10, refill `HUB_READ_CURSOR_PER_SECOND` 2/s). | Dropped silently; clients coalesce cursors anyway. |

A cursor may move **backwards**; this is how "Mark unread from here" works. Accepted cursors are upserted into `read_cursors(channel_id, user_id, last_read_id, read_at_ms, shared)` (schema v12, `WITHOUT ROWID`), using the hub clock for `read_at_ms`.

The hub then relays the cursor:

- If `share_receipt = 0`, it goes **only to the user's own connections**, which keeps other devices in sync.
- If `share_receipt = 1`, it goes to **every member** of the channel.

When a member leaves or is removed, their cursor row for that channel is deleted.

---

## 3. Bootstrap order

Two phases follow the membership phase. Each is paged per channel in batches of `HUB_BOOT_ROW_BATCH` (32) and is subject to the usual outbound-buffer backpressure:

```
… BOOT_CHANNELS → BOOT_MEMBERS → BOOT_PINS → BOOT_READ_CURSORS → BOOT_EMOTES → …
```

- **`BOOT_PINS`** sends one `PIN_UPDATE(is_pinned = 1)` for every pin in each channel the user belongs to.
- **`BOOT_READ_CURSORS`** sends, for each such channel, the user's **own** cursor plus every other member's **shared** cursor. Private cursors of other users are never sent.

The client therefore clears its pin and receipt tables on `WELCOME` and rebuilds them from the bootstrap. A bootstrap cursor older than the session (`read_at_ms` < connect time) that would move the local watermark backwards is ignored, so a stale device cannot undo reading done while it was offline.

---

## 4. Client behaviour (informative)

| Feature | Behaviour |
| --- | --- |
| Typing (send) | At most one `TYPING` per channel every 3 s while the composer text changes. The throttle resets when a message is sent. |
| Typing (show) | A peer expires 5 s after their last `TYPING`, or at once when they post. A fixed-height "… is typing…" line under the composer keeps the layout from jumping. |
| Read cursor | Coalesced to at most one `READ_CURSOR` per second. It is re-sent for the active channel after every `WELCOME`. |
| Read receipts | Off by default (`read_receipts` preference). When off, cursors are sent with `share_receipt = 0` and no "Seen by" is shown. |
| New-messages divider | Placed above the first message from someone else newer than the watermark captured when the channel was opened. |
| Mark unread | Sets the cursor to `message_id − 1` (ids are hub-global and increasing). The channel stays unread until the user switches away. |

---

## 5. `clack://` message permalinks

```
clack://<hub_fingerprint>/<channel_id>/<message_id>
```

- `<hub_fingerprint>` is the hub's pinned identity fingerprint as **exactly 32 hex digits**: the `ab12 cd34 …` display form with the spaces removed. Parsing lowercases it.
- `<channel_id>` and `<message_id>` are decimal and non-zero, with no sign, no leading zeros and a value ≤ `INT64_MAX`.
- The scheme matches case-insensitively. The URI is at most `PERMALINK_MAX_URI_BYTES` (80) bytes.

Anything else is rejected, including a query, fragment, user info, port, percent-encoding, whitespace, an extra path segment or a trailing slash. `clack://invite/…` links (v12) are **not** permalinks and are rejected by this parser.

### Deep-link security

A permalink can arrive from three places: `clack --open <uri>` (or a bare `clack://` argument), a text drop on the window, or the OS URL handler (which SDL3 delivers as a drop). All three are treated as hostile input. Opening a permalink:

1. Parses the URI strictly (`permalink_parse`, a pure, SDL-free routine in `clack_ui_logic`).
2. Opens it only in a workspace that **already exists locally** and whose **pinned hub fingerprint matches** `<hub_fingerprint>`.
3. Jumps only to a channel that workspace already knows.
4. **Never** connects to an unknown hub, creates a workspace, joins a channel or sends a message because of a link.

An unknown hub, an unknown channel or a malformed link shows a notice and does nothing else.

URL-scheme registration templates are in `deploy/url-scheme/`:

- `Info.plist.snippet`: a macOS `CFBundleURLTypes` entry.
- `clack.desktop`: a Linux desktop entry with `MimeType=x-scheme-handler/clack` and `Exec=clack %u`.

---

## 6. Ordering example

```
alice                         hub                          bob
  PIN_SET(ch, m, 1) ───────▶
                              ◀ membership, pinnable, cap
                    ◀──────── PIN_UPDATE ─────────────────▶
  TYPING(ch) ──────────────▶  (≤ 1 per 2 s per connection)
                              TYPING(ch, alice) ──────────▶
  READ_CURSOR(ch, m, 0) ───▶
  ◀── READ_CURSOR(ch, m, alice, t)   (own devices only)
```
