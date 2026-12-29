# Wire Protocol v21 (Direct Calls over IPv6)

Protocol v21 (`PROTO_VERSION = 21`) makes room for an IPv6 address in the two packets that tell a call participant where the other one is. Everything else is unchanged from [v20](protocol_v20.md). As with every version, client and server must speak the same one.

| Packet | Direction | Body |
| :--- | :--- | :--- |
| `CALL_RING` `0x4F` | to client | `id call_id`, `id channel_id`, `id caller_id`, `bool want_video`, `bool relay_only`, `u8 media_pubkey[32]`, **`u8 peer_ip[16]`**, `u16 peer_udp_port`, `u16 relay_udp_port`, `u8 relay_token[16]` |
| `CALL_ANSWERED` `0x50` | to client | `id call_id`, `id callee_id`, `bool want_video`, `bool relay_only`, `u8 media_pubkey[32]`, **`u8 peer_ip[16]`**, `u16 peer_udp_port`, `u16 relay_udp_port`, `u8 relay_token[16]` |

`peer_ip` replaces `u32 peer_ip_be`:

- An IPv6 address in network byte order. An IPv4 address is written as `::ffff:a.b.c.d`.
- All zeros means that there is no direct address: either side asked for relay-only, or the server saw a link-local address (`fe80::/10`), which means nothing on another machine.

How the address is chosen and used is in [`realtime_media.md`](realtime_media.md#2-nat-traversal-stun-lite-and-zero-knowledge-udp-relay-turn-equivalent).
