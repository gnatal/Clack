# Wire Protocol v17 (Part 19 — Group Huddles & SFU Relay)

`PROTO_VERSION = 17`. Builds on [protocol_v16.md](protocol_v16.md) by upgrading real-time calls from 1:1 sessions to **Group Huddles**: drop-in channel and Group DM rooms backed by a zero-knowledge SFU-style encrypted UDP media relay, pairwise X25519 group media key distribution and rotation, screen-share tracks, live annotation vectors, huddle threads, and mandatory recording disclosure.

All wire integers are big-endian. Every length, count, and flag bitmask is bounds-checked before allocation or state mutation.

---

## 1. Control Plane Packets (TCP / TLS)

### 1.1 Participant State Bitmask (`ProtoHuddleStateFlags`)

| Bit | Constant | Meaning |
| :--- | :--- | :--- |
| `0x01` | `PROTO_HUDDLE_MUTED` | Microphone muted |
| `0x02` | `PROTO_HUDDLE_VIDEO` | Camera enabled |
| `0x04` | `PROTO_HUDDLE_SPEAKING` | Active speech detected |
| `0x08` | `PROTO_HUDDLE_SCREEN` | Screen sharing active |
| `0x10` | `PROTO_HUDDLE_RECORDING` | Local recording active (mandatory disclosure) |

Unknown flag bits (`& ~0x1F`) are rejected on encode and decode.

### 1.2 `PACKET_HUDDLE_START` (`0x36`, Client → Server)

Starts a huddle in `channel_id`, or joins the existing huddle if one is already active in that channel.

```text
channel_id   : u64    (non-zero; caller must be a member, channel not archived, not self-DM)
thread_id    : u64    (optional linked in-channel huddle thread root message id; 0 = none)
want_video   : u8     (0 or 1)
media_pubkey : [32]   ephemeral X25519 public key for pairwise group media key exchange
```

### 1.3 `PACKET_HUDDLE_JOIN` (`0x37`, Client → Server)

Drops into an active huddle by `huddle_id`.

```text
huddle_id    : u64    (non-zero)
want_video   : u8     (0 or 1)
media_pubkey : [32]   ephemeral X25519 public key
```

### 1.4 `PACKET_HUDDLE_LEAVE` (`0x38`, Client → Server)

```text
huddle_id    : u64    (non-zero)
```

Idempotent: leaving a huddle that has already ended succeeds silently. Disconnecting a chat connection automatically removes it from any active huddle.

### 1.5 `PACKET_HUDDLE_STATE` (`0x39`, Bidirectional)

Reports or broadcasts participant state changes (mute, video, speaking, screen share, recording) and optional `thread_id` linkage.

```text
huddle_id    : u64    (non-zero)
user_id      : u64    (0 on Client->Server; overwritten with authenticated sender id by hub)
thread_id    : u64    (0 = unchanged)
state_flags  : u8     (ProtoHuddleStateFlags bitmask)
```

**Security invariant (Recording Disclosure):** Whenever a client opens a local `CallRecorder`, it MUST set `PROTO_HUDDLE_RECORDING` in `PACKET_HUDDLE_STATE`. The hub broadcasts this state to every huddle participant, and clients render an unmistakable recording banner whenever any member has `PROTO_HUDDLE_RECORDING` set.

### 1.6 `PACKET_HUDDLE_KEY` (`0x3A`, Bidirectional)

Relays one pairwise-authenticated encrypted Group Media Key (`92` bytes) from sender to a specific recipient in the same huddle.

```text
huddle_id    : u64    (non-zero)
peer_user_id : u64    (recipient on Client->Server; rewritten to authenticated sender on Server->Client)
epoch        : u32    (non-zero sender media epoch)
sealed_key   : [92]   nonce[24] || crypto_box_easy(huddle_id || sender_id || epoch || tx_key[32])
```

The hub verifies that both sender and recipient are active participants in `huddle_id`, rewrites `peer_user_id` to the sender's authenticated `user_id`, and forwards the ciphertext without being able to decrypt `tx_key`.

### 1.7 `PACKET_HUDDLE_PARTICIPANTS` (`0x64`, Server → Client)

Authoritative room snapshot broadcast to every member of `channel_id` on start, join, leave, disconnect, and during connection bootstrap (`BOOT_HUDDLES`).

```text
huddle_id      : u64    (0 when the huddle has ended and count == 0)
channel_id     : u64    (non-zero)
thread_id      : u64    (0 = none)
relay_udp_port : u16    (hub UDP SFU port for joined participants; 0 for non-participants)
relay_token    : [16]   per-participant random UDP SFU routing token (zeroed for non-participants)
count          : u8     (0..PROTO_HUDDLE_MAX_PARTICIPANTS = 16)
repeat count times:
  user_id      : u64    (non-zero)
  state_flags  : u8     (ProtoHuddleStateFlags)
  media_pubkey : [32]   participant's ephemeral X25519 public key
```

---

## 2. Group Media Encryption (`GroupMediaCrypto`, `src/crypto/media_crypto.c`)

Each participant maintains:
- An ephemeral X25519 keypair (`public_key`, `secret_key`) in guarded libsodium memory.
- A random 256-bit `tx_key`, monotonic `tx_epoch` (starting at `1`), and monotonic `tx_seq` (reset to `0` on rotation).
- Up to `16` peer slots, each storing `(user_id, epoch, rx_key[32])` and an independent 64-packet sliding-window replay filter.

### 2.1 Group Media Datagram Format (`GROUP_MEDIA_MAGIC = 0xC7`)

Carried inside the outer UDP relay envelope `[0xC8][relay_token[16]][GroupMediaCrypto datagram]`:

```text
[0]      u8    magic     = 0xC7
[1]      u8    flags     (MEDIA_FLAG_VIDEO=0x01, CONTROL=0x02, SCREEN=0x04, ANNOTATE=0x08)
[2..9]   u64be huddle_id
[10..17] u64be sender_id
[18..21] u32be epoch
[22..29] u64be seq       (1..UINT64_MAX; never wraps)
[30..]   AEAD XChaCha20-Poly1305 ciphertext + 16-byte Poly1305 tag
```

- All 30 header bytes are bound as AEAD Additional Authenticated Data (AAD).
- The 24-byte nonce is constructed from `(huddle_id, epoch, sender_id_fold, seq)`.
- **Immediate Key Rotation:** Whenever `PACKET_HUDDLE_PARTICIPANTS` reports a join or leave, each remaining participant removes any departed peer's `rx_key`, calls `group_media_crypto_rotate()` to generate a fresh `tx_key` and bump `tx_epoch`, and distributes the new key pairwise via `PACKET_HUDDLE_KEY`. A participant whose `media_pubkey` changed (they left and came back) counts as departed first. Departed peers cannot decrypt subsequent epochs, and key downgrades (`epoch < peer->epoch`) are rejected.

---

## 3. Zero-Knowledge SFU Relay & Amplification Defense (`server/features/calls/hub_call.c`)

- Each participant sends a 17-byte `[0xC8][relay_token[16]]` probe to register its UDP NAT address with the hub.
- For every subsequent datagram, the hub looks up the sender's `HubHuddleParticipant` by constant-time token comparison, swaps `relay_token` for each other active participant's token, and forwards the encrypted `GroupMediaCrypto` datagram verbatim.
- **Bandwidth Amplification Cap:** Each sender is metered over 1-second windows (`HUB_HUDDLE_MAX_BYTES_PER_SEC = 512 KiB/s` for `MEDIA_FLAG_VIDEO | MEDIA_FLAG_SCREEN`, plus `32 KiB/s` headroom for audio/control). Excess video/screen packets are dropped cleanly before fan-out without affecting audio or other participants.

---

## 4. Ephemeral Screen Annotation Wire Format (`CALL_MEDIA_ANNOTATE = 6`)

The desktop client sends it in 1:1 calls, inside the decrypted `MediaCrypto` payload. The same body fits a huddle's `GroupMediaCrypto` payload. Both use `MEDIA_FLAG_ANNOTATE`, and the body comes after the 5-byte `CallMediaKind` + `timestamp_ms` header:

```text
kind        : u8    (1 = FREEHAND, 2 = ARROW, 3 = CLEAR)
stroke_id   : u32be
color_rgba  : u32be (0xRRGGBBAA)
width_px    : u8    (1..16)
point_count : u8    (FREEHAND: 2..32, ARROW: 2, CLEAR: 0)
repeat point_count times:
  x         : u16be (normalized 0..65535 across shared screen width)
  y         : u16be (normalized 0..65535 across shared screen height)
```

Maximum wire size is `139` bytes. Strokes automatically fade out after `5000 ms`.
