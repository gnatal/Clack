# `server/features/calls/` Notes

Call and huddle signaling and the UDP relay.

## `hub_call.c`
- **File overview:** Voice & video call signaling and encrypted UDP media relay (Part 6).
- **File overview:** Security invariants: Membership in the call's channel is verified server-side on every action. Privacy ("Relay Only"): if EITHER participant sets relay_only, the hub zeros out peer_ip_be and peer_udp_port so neither peer learns the other's IP address. Zero-knowledge relay: the UDP relay swaps an opaque 16-byte relay token and forwards the end-to-end encrypted MediaCrypto datagram verbatim. The hub never has call keys and cannot inspect or forge audio/video frames.
- `for (uint32_t i = 0; i < hub->conn_count; i++) {` — Named channel ring: dismiss ring banners on all other members.
- `ErrCode hub_call_open_udp(Hub *hub) {` — UDP relay & STUN-lite socket
- `addr.sin_port = htons(hub->port);` — Try matching the TCP port first (nice for firewalls); fall back to OS-chosen.
- `uint32_t ip_be = from->sin_addr.s_addr;` — Already network byte order.
- `return;` — NAT keepalive / endpoint registration only.
- `int64_t now = link_now_ms();` — Per-sender SFU bandwidth rate limit (mitigates 1-to-N video amplification).
- `for (uint8_t d = 0; d < PROTO_HUDDLE_MAX_PARTICIPANTS; d++) {` — Zero-knowledge SFU fan-out: swap outer relay token per recipient and forward the end-to-end encrypted GroupMediaCrypto payload verbatim.
- `static ProtoError hub_call_find_targets(const Hub *hub, int32_t ch, int32_t caller_idx,` — Signaling handlers
- `return PROTO_ERR_FORBIDDEN;` — Cannot call notes-to-self.
- `bool any_online = false;` — Named channel: check at least one online, non-busy peer exists.
- `Packet to_caller = {0};` — Tell the caller its call_id and relay credentials immediately.
- `Packet ring = to_caller;` — Ring the target peer (DM) or every online free member of the channel.
- `for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {` — Check callee isn't busy in some OTHER call.
- `if (call->callee_user_index < 0) {` — In a named channel, dismiss the ring on other members before answering.
- `Packet confirm = {0};` — Confirm to callee with effective relay mode and caller's endpoint (if allowed).
- `return ERR_OK;` — Idempotent: both peers may hang up at once.
- `static HubHuddle *hub_huddle_find_by_id(Hub *hub, uint64_t huddle_id) {` — Part 19: Group Huddles (drop-in channel rooms + SFU signaling)
- `HubHuddleParticipant *slot = hub_huddle_find_participant_by_user(h, user_id);` — If this user is already in the huddle (e.g. re-joining from same/new tab), update slot.
- `return ERR_OK;` — Idempotent.
- `return ERR_OK;` — Recipient may have just left.
- `fwd.data.huddle_key.peer_user_id = sender->user_id;` — Authoritative sender id.
