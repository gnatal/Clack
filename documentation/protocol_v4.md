# Clack Wire Protocol v4 (emoji, emotes, reactions)

v4 extends [`protocol_v3.md`](protocol_v3.md) with custom emotes and
message reactions. Everything else is unchanged: framing, handshake,
encryption, the data link and the v3 packets. Only the version byte is now
`4`, and v3 peers are refused with `ERR_UNSUPPORTED_VERSION`.

Implementation: `src/net/protocol.c`, `src/net/transfer.c` (EMOTE_ADD after
an upload), `server/features/media/hub_emoji.c`, `server/hub/hub_bootstrap.c` (sync).

## 1. New field type

| Notation | Encoding | Rules |
| -------- | -------- | ----- |
| `emoji_name` | `u8 len` + bytes | 1–32 bytes of `[a-z0-9_+-]` (`emoji_name_is_valid`). In `EMOTE_ADD` / `EMOTE`, also not a standard shortcode (`emote_name_is_valid`) |

Booleans are a `u8` that must be 0 or 1; anything else is malformed.

## 2. New and changed packets

### 2.1 Client → hub (chat link)

| Type | Name | Body |
| ---: | ---- | ---- |
| `0x05` | `SYNC` | `id channel`, `id after_id`, **`u64 after_reaction_seq`** |
| `0x0A` | `REACT` | `id channel`, `id message`, `emoji_name`, `bool is_add` |
| `0x0B` | `EMOTE_ADD` | `emoji_name` (emote rules), `sha256`, `u64 size` (1–262 144) |

### 2.2 Hub → client (chat link)

| Type | Name | Body |
| ---: | ---- | ---- |
| `0x46` | `SYNC_DONE` | `id channel`, `id up_to_id`, **`u64 up_to_reaction_seq`**, `bool has_more` |
| `0x4C` | `EMOTE` | `id emote`, `id creator`, `emoji_name`, `sha256`, `u64 size` |
| `0x4D` | `REACTION` | `id channel`, `id message`, `id user`, `u64 seq`, `emoji_name`, `bool is_active` |

### 2.3 New error codes

| Code | Name | Meaning |
| ---: | ---- | ------- |
| 12 | `UNKNOWN_EMOJI` | Reaction name is neither a standard shortcode nor a registered emote |
| 13 | `EMOTE_EXISTS` | Emote name already taken |

`LIMIT_REACHED` (existing) is also used for: 20 distinct reaction names on
one message, or 512 emotes on the hub. `FORBIDDEN` is used when the message
is not in the named channel.

## 3. Custom emotes

```
client                                   hub
  │  (data link) BLOB_PUT / CHUNKs ──────►│  stores blob, records owner
  │  (chat link) EMOTE_ADD name sha size ►│  checks: rate limit, name unique,
  │                                       │  count < 512, caller OWNS the blob
  │                                       │  with exactly `size`, size ≤ 256 KiB
  │◄────────── EMOTE (to every chat link) │  inserted into `emotes`
```

* The image is uploaded like an attachment. `EMOTE_ADD` is sent after
  `BLOB_PUT_DONE`, which is proof of possession, as for `SEND_ATTACHMENT`.
* The hub does not decode images. Every client re-checks the limits when
  decoding (128 × 128 px, 64 frames). An emote that breaks them is shown as
  its `:name:` text.
* **Bootstrap**: after `WELCOME`, all emotes are sent (`EMOTE` packets) in
  the `BOOT_EMOTES` phase, after users, channels and members.
* **Visibility**: emote blobs may be fetched by any authenticated user
  (`BLOB_GET`). The visibility query also checks `emotes.sha`.

## 4. Reactions

* `REACT` toggles one (message, user, name) key. Adding an active reaction
  or removing an absent one is a silent no-op: no seq, no broadcast.
* Checks, in order: channel membership (`FORBIDDEN`), rate limit (one token
  per change), the message belongs to the channel (`FORBIDDEN`), the name is
  known (`UNKNOWN_EMOJI`), and at most 20 distinct active names on the
  message when adding a new name (`LIMIT_REACHED`).
* Every change gets the next **hub-wide `seq`** (strictly increasing). The
  hub stores the latest state per key and fans `REACTION` out to the
  channel's synced members, the sender included. Clients apply reactions
  only from these echoes, so every client shows the same counts.
* **Backfill**: `SYNC` carries `after_reaction_seq`. When the message part
  of a sync is complete (`has_more` would be false), the hub sends every
  `REACTION` in that channel with `seq > after_reaction_seq`, in seq order,
  within the page budget (at most 1024 per page). `SYNC_DONE` reports the
  last seq sent; if `has_more`, the client syncs again from there. Reactions
  always follow the messages they refer to.
* **Client storage**: `REACTION` upserts the key only if its seq is newer
  than the stored one, so live and backfilled copies can arrive in any
  order. The channel watermark is `MAX(seq)` in the local database.

## 5. Limits summary

| Limit | Value |
| ----- | ----- |
| Emote / shortcode name | 1–32 bytes `[a-z0-9_+-]` |
| Emote file size | 256 KiB |
| Emote dimensions / frames | 128 × 128 px, 64 frames (checked by decoders) |
| Emotes per hub | 512 |
| Distinct reaction names per message | 20 |
| Reaction rows per sync page | 1024 (and the page byte budget) |
