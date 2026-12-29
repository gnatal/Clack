# `server/features/calls/` Notes

Call and huddle signaling and the UDP relay.

## `calls_api.h`
- `ErrCode hub_call_open_udp(Hub *hub);` — --- Calls and UDP relay (hub_call.c, Part 6) ---
- `ErrCode hub_handle_huddle_start(Hub *hub, HubConn *conn, const Packet *packet);` — Part 19: Group Huddles (hub_call.c).

## `calls_internal.h`
- **File overview:** Private to the calls files: helpers hub_call.c, hub_huddle.c and hub_udp_relay.c share. Not part of the calls API (`calls_api.h`).

## `calls_state.h`
- `#define HUB_HUDDLE_MAX_BYTES_PER_SEC (512u * 1024u)` — Per-sender video/screen cap.
- `#define HUB_HUDDLE_AUDIO_HEADROOM    (32u * 1024u)` — Extra headroom for audio/control.
- `int64_t rate_window_start_ms;` — Per-sender SFU bandwidth cap (prevents 1-to-N video amplification).
- `int32_t callee_user_index;` — -1 while ringing a named channel.
- `int udp_fd;` — Part 6: encrypted UDP media relay & STUN-lite socket.
- `int udp_fd_v6;` — Only with is_loopback_only: [::1] on the same port, because no single socket covers both loopback addresses without listening on every interface. -1 otherwise; `udp_fd` is then dual-stack.
- `HubCall *calls;` — Calls (Part 6) & Group Huddles (Part 19).

## `hub_call.c`
- **File overview:** 1:1 voice and video call signaling (Part 6): start, accept, hang up, media state, ring deadlines and cleanup when a connection closes.
- **File overview:** Security invariants: Membership in the call's channel is verified server-side on every action. Privacy ("Relay Only"): if EITHER participant sets relay_only, the hub zeros out peer_ip and peer_udp_port so neither peer learns the other's IP address. Zero-knowledge relay: the UDP relay swaps an opaque 16-byte relay token and forwards the end-to-end encrypted MediaCrypto datagram verbatim. The hub never has call keys and cannot inspect or forge audio/video frames.
- `for (uint32_t i = 0; i < hub->conn_count; i++) {` — Named channel ring: dismiss ring banners on all other members.
- `static void hub_call_direct_ip(const HubConn *conn, uint32_t local_ip_be, uint8_t out_ip[PROTO_IP_BYTES]) {` — The desktop client sends 0 for its own address, so this is the address its chat connection comes from. All zeros when there is none to share; the peer then uses the relay.
- `static ProtoError hub_call_find_targets(const Hub *hub, int32_t ch, int32_t caller_idx,` — Signaling handlers
- `return PROTO_ERR_FORBIDDEN;` — Cannot call notes-to-self.
- `bool any_online = false;` — Named channel: check at least one online, non-busy peer exists.
- `Packet to_caller = hub_call_ring_packet(hub, call);` — Tell the caller its call_id and relay credentials immediately.
- `Packet ring = to_caller;` — Ring the target peer (DM) or every online free member of the channel.
- `for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {` — Check callee isn't busy in some OTHER call.
- `if (call->callee_user_index < 0) {` — In a named channel, dismiss the ring on other members before answering.
- `static void hub_call_confirm_callee(Hub *hub, const HubCall *call, HubConn *conn, bool is_relay) {` — Confirm to callee with effective relay mode and caller's endpoint (if allowed).
- `return ERR_OK;` — Idempotent: both peers may hang up at once.

## `hub_huddle.c`
- **File overview:** Group huddles in a channel: start, join, leave, per-participant media state and key distribution, the participant list broadcast, bootstrap of active huddles, and cleanup when a connection closes. Membership in the channel is checked on every action.
- `static HubHuddle *hub_huddle_find_by_id(Hub *hub, uint64_t huddle_id) {` — Part 19: Group Huddles (drop-in channel rooms + SFU signaling)
- `HubHuddleParticipant *slot = hub_huddle_find_participant_by_user(h, user_id);` — If this user is already in the huddle (e.g. re-joining from same/new tab), update slot.
- `return ERR_OK;` — Idempotent.
- `return ERR_OK;` — Recipient may have just left.
- `fwd.data.huddle_key.peer_user_id = sender->user_id;` — Authoritative sender id.

## `hub_udp_relay.c`
- **File overview:** The hub's UDP socket, polled in the main loop: STUN-style replies tell a client its observed address; relay packets carry a per-participant relay token (compared in constant time) and are forwarded to the other call party or huddle members. Huddle senders are capped per second (`HUB_HUDDLE_MAX_BYTES_PER_SEC`, plus audio headroom) and excess packets are dropped and counted.
- `static ErrCode hub_udp_open_scope(PlatUdpScope scope, uint16_t port, PlatUdpSocket *out) {` — Try matching the TCP port first (nice for firewalls); fall back to OS-chosen.
- `ErrCode hub_call_open_udp(Hub *hub) {` — UDP relay & STUN-lite socket
- `if (!plat_udp_addr_get_ipv4(from, &ip)) {` — The reply has room for an IPv4 address only; 0 tells an IPv6 client that it has none.
- `return;` — NAT keepalive / endpoint registration only.
- `int64_t now = link_now_ms();` — Per-sender SFU bandwidth rate limit (mitigates 1-to-N video amplification).
- `for (uint8_t d = 0; d < PROTO_HUDDLE_MAX_PARTICIPANTS; d++) {` — Zero-knowledge SFU fan-out: swap outer relay token per recipient and forward the end-to-end encrypted GroupMediaCrypto payload verbatim.
