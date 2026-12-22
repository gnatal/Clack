# Clack Wire Protocol v7 (voice & video calls)

v7 extends [`protocol_v6.md`](protocol_v6.md) with real-time voice and video
call signaling. The handshake, framing, encryption, data link, and all v6
packets remain unchanged. The version byte is now `7`. Older peers are refused
with `ERR_UNSUPPORTED_VERSION`.

Implementation: `src/net/protocol.h/.c`, `src/net/call_wire.h`,
`server/features/calls/hub_call.c`.

## 1. New Packets

### 1.1 Client → hub (`0x10`–`0x13`)

| Type | Name | Body | Notes |
| ---- | ---- | ---- | ----- |
| `0x10` | `CALL_START` | `id channel, bool want_video, bool relay_only, u8 media_pubkey[32], u32 local_ip_be, u16 udp_port` | Start a call in a DM or channel |
| `0x11` | `CALL_ACCEPT` | `id call_id, bool want_video, bool relay_only, u8 media_pubkey[32], u32 local_ip_be, u16 udp_port` | Accept an incoming ring |
| `0x12` | `CALL_HANGUP` | `id call_id, u8 reason` | End, cancel, or decline a call |
| `0x13` | `CALL_MEDIA_STATE` | `id call_id, bool is_muted, bool has_video, bool is_speaking` | Live peer UI badge state |

`reason` values (`ProtoCallEndReason`):
* `0`: `NORMAL` (hang up)
* `1`: `DECLINED`
* `2`: `BUSY`
* `3`: `TIMEOUT` (45 s unanswered ring timeout)
* `4`: `DROPPED` (peer disconnected from hub)

### 1.2 Hub → client (`0x4F`–`0x52`)

| Type | Name | Body | Notes |
| ---- | ---- | ---- | ----- |
| `0x4F` | `CALL_RING` | `id call_id, id channel_id, id caller_id, bool want_video, bool relay_only, u8 media_pubkey[32], u32 peer_ip_be, u16 peer_udp_port, u16 relay_udp_port, u8 relay_token[16]` | Sent to caller (with `caller_id == self`) to confirm `call_id` + relay token, and to callee(s) to ring |
| `0x50` | `CALL_ANSWERED` | `id call_id, id callee_id, bool want_video, bool relay_only, u8 media_pubkey[32], u32 peer_ip_be, u16 peer_udp_port, u16 relay_udp_port, u8 relay_token[16]` | Sent to both participants when callee accepts |
| `0x51` | `CALL_ENDED` | `id call_id, u64 by_user_id, u8 reason` | `by_user_id == 0` for hub-initiated timeouts |
| `0x52` | `CALL_STATE` | `id call_id, id user_id, bool is_muted, bool has_video, bool is_speaking` | Forwarded from the other call leg |

## 2. New Error Codes (`PACKET_ERROR`)

| Code | Name | Meaning |
| ---: | ---- | ------- |
| `16` | `CALL_BUSY` | Caller or callee is already in an active or ringing call |
| `17` | `NO_SUCH_CALL` | Unknown `call_id`, or call already answered/ended |
| `18` | `PEER_OFFLINE` | Target peer (or all other channel members) offline |

## 3. Security & Privacy Rules

* All signaling packets require authentication on a chat connection and
  server-side channel membership checks (`hub_is_member`).
* Calling notes-to-self (`dm_user_ids[0] == dm_user_ids[1]`) is rejected with
  `ERROR FORBIDDEN`.
* If either caller or callee sets `relay_only = 1`, the hub enforces
  `relay_only = 1` and zeros `peer_ip_be = 0` and `peer_udp_port = 0` for both
  sides so neither peer learns the other's IP address.
* See [`realtime_media.md`](realtime_media.md) for the UDP datagram formats
  (`0xC6` MediaCrypto, `0xC8` zero-knowledge relay, `0xC9`/`0xCA` STUN-lite).
