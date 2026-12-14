// Voice & video call signaling and encrypted UDP media relay (Part 6).
//
// Security invariants:
//   * Membership in the call's channel is verified server-side on every action.
//   * Privacy ("Relay Only"): if EITHER participant sets relay_only, the hub
//     zeros out peer_ip_be and peer_udp_port so neither peer learns the other's
//     IP address.
//   * Zero-knowledge relay: the UDP relay swaps an opaque 16-byte relay token
//     and forwards the end-to-end encrypted MediaCrypto datagram verbatim. The
//     hub never has call keys and cannot inspect or forge audio/video frames.

#include <errno.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/media_crypto.h"
#include "hub_internal.h"
#include "platform/plat_net.h"
#include "net/call_wire.h"

#define HUB_UDP_BATCH_MAX 128u

static bool hub_call_conn_is_chat(const HubConn *conn) {
    return conn != NULL && conn->user_index >= 0 && !conn->should_close && !conn->is_data;
}

static HubCall *hub_call_find(Hub *hub, uint64_t call_id) {
    if (hub->calls == NULL || call_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        if (hub->calls[i].is_active && hub->calls[i].call_id == call_id) {
            return &hub->calls[i];
        }
    }
    return NULL;
}

static HubCall *hub_call_alloc(Hub *hub) {
    if (hub->calls == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        if (!hub->calls[i].is_active) {
            memset(&hub->calls[i], 0, sizeof(hub->calls[i]));
            return &hub->calls[i];
        }
    }
    return NULL;
}

static bool hub_user_in_call(const Hub *hub, int32_t user_index) {
    if (hub->calls == NULL || user_index < 0) {
        return false;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        const HubCall *c = &hub->calls[i];
        if (!c->is_active) {
            continue;
        }
        if (c->caller_user_index == user_index ||
            (c->is_answered && c->callee_user_index == user_index) ||
            (!c->is_answered && c->callee_user_index == user_index)) {
            return true;
        }
    }
    return false;
}

static void hub_call_clear(HubCall *call) {
    crypto_wipe(call->caller_relay_token, sizeof(call->caller_relay_token));
    crypto_wipe(call->callee_relay_token, sizeof(call->callee_relay_token));
    memset(call, 0, sizeof(*call));
}

static uint32_t hub_conn_observed_ip_be(const HubConn *conn) {
    struct sockaddr_in addr = {0};
    socklen_t len = (socklen_t)sizeof(addr);
    if (plat_getpeername(link_fd(conn->link), (struct sockaddr *)&addr, &len) == 0 &&
        addr.sin_family == AF_INET) {
        return ntohl(addr.sin_addr.s_addr);
    }
    return 0;
}

static void hub_call_send_to_user(Hub *hub, int32_t user_index, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *c = hub->conns[i];
        if (hub_call_conn_is_chat(c) && c->user_index == user_index) {
            hub_send(c, p);
        }
    }
}

static void hub_call_notify_ended(Hub *hub, const HubCall *call, uint64_t by_user_id,
                                  ProtoCallEndReason reason, uint64_t skip_serial) {
    Packet end = {0};
    end.type = PACKET_CALL_ENDED;
    end.data.call_ended.call_id = call->call_id;
    end.data.call_ended.by_user_id = by_user_id;
    end.data.call_ended.reason = reason;

    HubConn *caller = hub_find_conn_by_serial(hub, call->caller_conn_serial);
    if (hub_call_conn_is_chat(caller) && caller->serial != skip_serial) {
        hub_send(caller, &end);
    }
    if (call->is_answered) {
        HubConn *callee = hub_find_conn_by_serial(hub, call->callee_conn_serial);
        if (hub_call_conn_is_chat(callee) && callee->serial != skip_serial) {
            hub_send(callee, &end);
        }
        return;
    }
    if (call->callee_user_index >= 0) {
        hub_call_send_to_user(hub, call->callee_user_index, &end);
    } else {
        // Named channel ring: dismiss ring banners on all other members.
        for (uint32_t i = 0; i < hub->conn_count; i++) {
            HubConn *c = hub->conns[i];
            if (hub_call_conn_is_chat(c) && c->serial != skip_serial &&
                c->user_index != call->caller_user_index &&
                hub_is_member(hub, c->user_index, call->channel_index)) {
                hub_send(c, &end);
            }
        }
    }
}

// ===========================================================================
// UDP relay & STUN-lite socket
// ===========================================================================

ErrCode hub_call_open_udp(Hub *hub) {
    int fd = plat_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return ERR_NET;
    }
    plat_socket_set_listen_reuse(fd);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(hub->config.is_loopback_only ? INADDR_LOOPBACK : INADDR_ANY);
    // Try matching the TCP port first (nice for firewalls); fall back to OS-chosen.
    addr.sin_port = htons(hub->port);
    if (plat_bind(fd, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) < 0) {
        addr.sin_port = 0;
        if (plat_bind(fd, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) < 0) {
            plat_socket_close(fd);
            return ERR_NET;
        }
    }
    socklen_t addr_len = (socklen_t)sizeof(addr);
    if (link_set_nonblocking(fd) != ERR_OK ||
        plat_getsockname(fd, (struct sockaddr *)&addr, &addr_len) < 0) {
        plat_socket_close(fd);
        return ERR_NET;
    }
    hub->udp_fd = fd;
    hub->udp_port = ntohs(addr.sin_port);
    LOG_INFO("hub UDP call relay listening on port %u", (unsigned)hub->udp_port);
    return ERR_OK;
}

static void hub_udp_handle_stun(Hub *hub, const uint8_t *buf, const struct sockaddr_in *from) {
    uint8_t resp[CALL_UDP_STUN_RESP_BYTES];
    resp[0] = CALL_UDP_STUN_RESP_MAGIC;
    memcpy(&resp[1], &buf[1], CALL_UDP_STUN_TXN_BYTES);
    uint32_t ip_be = from->sin_addr.s_addr;  // Already network byte order.
    uint16_t port_be = from->sin_port;
    memcpy(&resp[1 + CALL_UDP_STUN_TXN_BYTES], &ip_be, 4);
    memcpy(&resp[1 + CALL_UDP_STUN_TXN_BYTES + 4], &port_be, 2);
    ssize_t ignored = plat_sendto(hub->udp_fd, resp, sizeof(resp), (const struct sockaddr *)from,
                                  (socklen_t)sizeof(*from));
    (void)ignored;
}

static void hub_udp_handle_huddle_relay(Hub *hub, uint8_t *buf, size_t len,
                                        const struct sockaddr_in *from) {
    if (hub->huddles == NULL) {
        return;
    }
    const uint8_t *tok = &buf[1];
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        HubHuddle *h = &hub->huddles[i];
        if (!h->is_active) {
            continue;
        }
        int32_t sender_slot = -1;
        for (uint8_t p = 0; p < PROTO_HUDDLE_MAX_PARTICIPANTS; p++) {
            if (h->participants[p].is_active &&
                crypto_bytes_equal(tok, h->participants[p].relay_token, PROTO_RELAY_TOKEN_BYTES)) {
                sender_slot = (int32_t)p;
                break;
            }
        }
        if (sender_slot < 0) {
            continue;
        }
        HubHuddleParticipant *sender = &h->participants[sender_slot];
        sender->udp_addr = *from;
        sender->has_udp = true;
        if (len <= CALL_UDP_RELAY_HDR_BYTES) {
            return;  // NAT keepalive / endpoint registration only.
        }

        // Per-sender SFU bandwidth rate limit (mitigates 1-to-N video amplification).
        int64_t now = link_now_ms();
        if (sender->rate_window_start_ms == 0 || now - sender->rate_window_start_ms >= 1000) {
            sender->rate_window_start_ms = now;
            sender->rate_window_bytes = 0;
        }
        bool is_video = false;
        if (len >= CALL_UDP_RELAY_HDR_BYTES + 2u &&
            buf[CALL_UDP_RELAY_HDR_BYTES] == GROUP_MEDIA_MAGIC) {
            uint8_t mflags = buf[CALL_UDP_RELAY_HDR_BYTES + 1u];
            is_video = (mflags & (MEDIA_FLAG_VIDEO | MEDIA_FLAG_SCREEN)) != 0;
        }
        uint64_t cap = is_video ? HUB_HUDDLE_MAX_BYTES_PER_SEC
                                : (HUB_HUDDLE_MAX_BYTES_PER_SEC + HUB_HUDDLE_AUDIO_HEADROOM);
        if (sender->rate_window_bytes + (uint64_t)len > cap) {
            sender->dropped_packets++;
            return;
        }
        sender->rate_window_bytes += (uint64_t)len;

        // Zero-knowledge SFU fan-out: swap outer relay token per recipient and
        // forward the end-to-end encrypted GroupMediaCrypto payload verbatim.
        for (uint8_t d = 0; d < PROTO_HUDDLE_MAX_PARTICIPANTS; d++) {
            if ((int32_t)d == sender_slot) {
                continue;
            }
            const HubHuddleParticipant *dst = &h->participants[d];
            if (!dst->is_active || !dst->has_udp) {
                continue;
            }
            memcpy(&buf[1], dst->relay_token, PROTO_RELAY_TOKEN_BYTES);
            ssize_t ignored = plat_sendto(hub->udp_fd, buf, len,
                                          (const struct sockaddr *)&dst->udp_addr,
                                          (socklen_t)sizeof(dst->udp_addr));
            (void)ignored;
        }
        return;
    }
}

static void hub_udp_handle_relay(Hub *hub, uint8_t *buf, size_t len,
                                 const struct sockaddr_in *from) {
    if (hub->calls != NULL) {
        const uint8_t *tok = &buf[1];
        for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
            HubCall *c = &hub->calls[i];
            if (!c->is_active) {
                continue;
            }
            bool is_caller = crypto_bytes_equal(tok, c->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
            bool is_callee = !is_caller &&
                             crypto_bytes_equal(tok, c->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
            if (!is_caller && !is_callee) {
                continue;
            }
            if (is_caller) {
                c->caller_udp_addr = *from;
                c->has_caller_udp = true;
                if (len > CALL_UDP_RELAY_HDR_BYTES && c->has_callee_udp) {
                    memcpy(&buf[1], c->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
                    ssize_t ignored = plat_sendto(hub->udp_fd, buf, len, (const struct sockaddr *)&c->callee_udp_addr,
                                                  (socklen_t)sizeof(c->callee_udp_addr));
                    (void)ignored;
                }
            } else {
                c->callee_udp_addr = *from;
                c->has_callee_udp = true;
                if (len > CALL_UDP_RELAY_HDR_BYTES && c->has_caller_udp) {
                    memcpy(&buf[1], c->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
                    ssize_t ignored = plat_sendto(hub->udp_fd, buf, len, (const struct sockaddr *)&c->caller_udp_addr,
                                                  (socklen_t)sizeof(c->caller_udp_addr));
                    (void)ignored;
                }
            }
            return;
        }
    }
    hub_udp_handle_huddle_relay(hub, buf, len, from);
}

void hub_call_on_udp_readable(Hub *hub) {
    if (hub->udp_fd < 0) {
        return;
    }
    uint8_t buf[CALL_UDP_MAX_DATAGRAM];
    for (uint32_t i = 0; i < HUB_UDP_BATCH_MAX; i++) {
        struct sockaddr_in from = {0};
        socklen_t from_len = (socklen_t)sizeof(from);
        ssize_t n = plat_recvfrom(hub->udp_fd, buf, sizeof(buf), (struct sockaddr *)&from, &from_len);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return;
            }
            return;
        }
        if (from.sin_family != AF_INET) {
            continue;
        }
        size_t len = (size_t)n;
        if (len == CALL_UDP_STUN_REQ_BYTES && buf[0] == CALL_UDP_STUN_REQ_MAGIC) {
            hub_udp_handle_stun(hub, buf, &from);
        } else if (len >= CALL_UDP_RELAY_HDR_BYTES && buf[0] == CALL_UDP_RELAY_MAGIC) {
            hub_udp_handle_relay(hub, buf, len, &from);
        }
    }
}

// ===========================================================================
// Signaling handlers
// ===========================================================================

static ProtoError hub_call_find_targets(const Hub *hub, int32_t ch, int32_t caller_idx,
                                        int32_t *out_dm_callee) {
    const HubChannel *channel = &hub->channels[ch];
    if (channel->is_dm) {
        uint64_t self_id = hub->users[caller_idx].id;
        if (channel->dm_user_ids[0] == channel->dm_user_ids[1]) {
            return PROTO_ERR_FORBIDDEN;  // Cannot call notes-to-self.
        }
        uint64_t other_id = (channel->dm_user_ids[0] == self_id) ? channel->dm_user_ids[1]
                                                                 : channel->dm_user_ids[0];
        int32_t other = hub_find_user_by_id(hub, other_id);
        if (other < 0 || hub->users[other].online_count == 0) {
            return PROTO_ERR_PEER_OFFLINE;
        }
        if (hub_user_in_call(hub, other)) {
            return PROTO_ERR_CALL_BUSY;
        }
        *out_dm_callee = other;
        return (ProtoError)0;
    }
    // Named channel: check at least one online, non-busy peer exists.
    bool any_online = false;
    bool any_free = false;
    for (uint32_t u = 0; u < hub->user_count; u++) {
        if ((int32_t)u == caller_idx || !hub_is_member(hub, (int32_t)u, ch)) {
            continue;
        }
        if (hub->users[u].online_count > 0) {
            any_online = true;
            if (!hub_user_in_call(hub, (int32_t)u)) {
                any_free = true;
            }
        }
    }
    if (!any_online) {
        return PROTO_ERR_PEER_OFFLINE;
    }
    if (!any_free) {
        return PROTO_ERR_CALL_BUSY;
    }
    *out_dm_callee = -1;
    return (ProtoError)0;
}

ErrCode hub_handle_call_start(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.call_start.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    if (hub_user_in_call(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_CALL_BUSY, channel_id);
        return ERR_OK;
    }
    int32_t dm_callee = -1;
    ProtoError target_err = hub_call_find_targets(hub, ch, conn->user_index, &dm_callee);
    if (target_err != (ProtoError)0) {
        hub_send_error(conn, target_err, channel_id);
        return ERR_OK;
    }
    HubCall *call = hub_call_alloc(hub);
    if (call == NULL) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
        return ERR_OK;
    }
    call->is_active = true;
    call->call_id = ++hub->next_call_id;
    call->channel_id = channel_id;
    call->channel_index = ch;
    call->caller_user_index = conn->user_index;
    call->caller_conn_serial = conn->serial;
    call->callee_user_index = dm_callee;
    call->want_video = p->data.call_start.want_video;
    call->caller_relay_only = p->data.call_start.relay_only;
    memcpy(call->caller_pubkey, p->data.call_start.media_pubkey, PROTO_KEY_BYTES);
    if (!call->caller_relay_only) {
        call->caller_ip_be = (p->data.call_start.local_ip_be != 0) ? p->data.call_start.local_ip_be
                                                                   : hub_conn_observed_ip_be(conn);
        call->caller_udp_port = p->data.call_start.udp_port;
    }
    crypto_random_bytes(call->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
    crypto_random_bytes(call->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
    call->ring_deadline_ms = link_now_ms() + HUB_CALL_RING_TIMEOUT_MS;

    // Tell the caller its call_id and relay credentials immediately.
    Packet to_caller = {0};
    to_caller.type = PACKET_CALL_RING;
    to_caller.data.call_ring.call_id = call->call_id;
    to_caller.data.call_ring.channel_id = channel_id;
    to_caller.data.call_ring.caller_id = hub->users[conn->user_index].id;
    to_caller.data.call_ring.want_video = call->want_video;
    to_caller.data.call_ring.relay_only = call->caller_relay_only;
    memcpy(to_caller.data.call_ring.media_pubkey, call->caller_pubkey, PROTO_KEY_BYTES);
    to_caller.data.call_ring.relay_udp_port = hub->udp_port;
    memcpy(to_caller.data.call_ring.relay_token, call->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
    hub_send(conn, &to_caller);

    // Ring the target peer (DM) or every online free member of the channel.
    Packet ring = to_caller;
    ring.data.call_ring.peer_ip_be = call->caller_relay_only ? 0u : call->caller_ip_be;
    ring.data.call_ring.peer_udp_port = call->caller_relay_only ? 0u : call->caller_udp_port;
    memcpy(ring.data.call_ring.relay_token, call->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
    if (dm_callee >= 0) {
        hub_call_send_to_user(hub, dm_callee, &ring);
    } else {
        for (uint32_t i = 0; i < hub->conn_count; i++) {
            HubConn *c = hub->conns[i];
            if (hub_call_conn_is_chat(c) && c->user_index != conn->user_index &&
                hub_is_member(hub, c->user_index, ch) && !hub_user_in_call(hub, c->user_index)) {
                hub_send(c, &ring);
            }
        }
    }
    return ERR_OK;
}

ErrCode hub_handle_call_accept(Hub *hub, HubConn *conn, const Packet *p) {
    HubCall *call = hub_call_find(hub, p->data.call_accept.call_id);
    if (call == NULL || call->is_answered) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_CALL, 0);
        return ERR_OK;
    }
    bool is_allowed = conn->user_index != call->caller_user_index &&
                      hub_is_member(hub, conn->user_index, call->channel_index) &&
                      (call->callee_user_index < 0 || call->callee_user_index == conn->user_index);
    if (!is_allowed) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, call->channel_id);
        return ERR_OK;
    }
    // Check callee isn't busy in some OTHER call.
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        const HubCall *other = &hub->calls[i];
        if (other->is_active && other != call &&
            (other->caller_user_index == conn->user_index ||
             other->callee_user_index == conn->user_index)) {
            hub_send_error(conn, PROTO_ERR_CALL_BUSY, call->channel_id);
            return ERR_OK;
        }
    }

    // In a named channel, dismiss the ring on other members before answering.
    if (call->callee_user_index < 0) {
        Packet dismiss = {0};
        dismiss.type = PACKET_CALL_ENDED;
        dismiss.data.call_ended.call_id = call->call_id;
        dismiss.data.call_ended.by_user_id = hub->users[conn->user_index].id;
        dismiss.data.call_ended.reason = PROTO_CALL_END_NORMAL;
        for (uint32_t i = 0; i < hub->conn_count; i++) {
            HubConn *c = hub->conns[i];
            if (hub_call_conn_is_chat(c) && c->user_index != call->caller_user_index &&
                c->serial != conn->serial && hub_is_member(hub, c->user_index, call->channel_index)) {
                hub_send(c, &dismiss);
            }
        }
    }

    call->is_answered = true;
    call->callee_user_index = conn->user_index;
    call->callee_conn_serial = conn->serial;
    call->callee_relay_only = p->data.call_accept.relay_only;
    bool effective_relay = call->caller_relay_only || call->callee_relay_only;

    uint32_t callee_ip = 0;
    uint16_t callee_port = 0;
    if (!effective_relay) {
        callee_ip = (p->data.call_accept.local_ip_be != 0) ? p->data.call_accept.local_ip_be
                                                           : hub_conn_observed_ip_be(conn);
        callee_port = p->data.call_accept.udp_port;
    }

    HubConn *caller = hub_find_conn_by_serial(hub, call->caller_conn_serial);
    if (hub_call_conn_is_chat(caller)) {
        Packet ans = {0};
        ans.type = PACKET_CALL_ANSWERED;
        ans.data.call_answered.call_id = call->call_id;
        ans.data.call_answered.callee_id = hub->users[conn->user_index].id;
        ans.data.call_answered.want_video = p->data.call_accept.want_video;
        ans.data.call_answered.relay_only = effective_relay;
        memcpy(ans.data.call_answered.media_pubkey, p->data.call_accept.media_pubkey, PROTO_KEY_BYTES);
        ans.data.call_answered.peer_ip_be = effective_relay ? 0u : callee_ip;
        ans.data.call_answered.peer_udp_port = effective_relay ? 0u : callee_port;
        ans.data.call_answered.relay_udp_port = hub->udp_port;
        memcpy(ans.data.call_answered.relay_token, call->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
        hub_send(caller, &ans);
    }

    // Confirm to callee with effective relay mode and caller's endpoint (if allowed).
    Packet confirm = {0};
    confirm.type = PACKET_CALL_ANSWERED;
    confirm.data.call_answered.call_id = call->call_id;
    confirm.data.call_answered.callee_id = hub->users[conn->user_index].id;
    confirm.data.call_answered.want_video = call->want_video;
    confirm.data.call_answered.relay_only = effective_relay;
    memcpy(confirm.data.call_answered.media_pubkey, call->caller_pubkey, PROTO_KEY_BYTES);
    confirm.data.call_answered.peer_ip_be = effective_relay ? 0u : call->caller_ip_be;
    confirm.data.call_answered.peer_udp_port = effective_relay ? 0u : call->caller_udp_port;
    confirm.data.call_answered.relay_udp_port = hub->udp_port;
    memcpy(confirm.data.call_answered.relay_token, call->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
    hub_send(conn, &confirm);
    return ERR_OK;
}

ErrCode hub_handle_call_hangup(Hub *hub, HubConn *conn, const Packet *p) {
    HubCall *call = hub_call_find(hub, p->data.call_hangup.call_id);
    if (call == NULL) {
        return ERR_OK;  // Idempotent: both peers may hang up at once.
    }
    bool is_participant = conn->user_index == call->caller_user_index ||
                          conn->user_index == call->callee_user_index ||
                          (!call->is_answered && call->callee_user_index < 0 &&
                           hub_is_member(hub, conn->user_index, call->channel_index));
    if (!is_participant) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, call->channel_id);
        return ERR_OK;
    }
    uint64_t by_id = hub->users[conn->user_index].id;
    hub_call_notify_ended(hub, call, by_id, p->data.call_hangup.reason, 0);
    hub_call_clear(call);
    return ERR_OK;
}

ErrCode hub_handle_call_media_state(Hub *hub, HubConn *conn, const Packet *p) {
    HubCall *call = hub_call_find(hub, p->data.call_media_state.call_id);
    if (call == NULL || !call->is_answered) {
        return ERR_OK;
    }
    uint64_t peer_serial = 0;
    if (conn->serial == call->caller_conn_serial) {
        peer_serial = call->callee_conn_serial;
    } else if (conn->serial == call->callee_conn_serial) {
        peer_serial = call->caller_conn_serial;
    } else {
        return ERR_OK;
    }
    HubConn *peer = hub_find_conn_by_serial(hub, peer_serial);
    if (hub_call_conn_is_chat(peer)) {
        Packet st = {0};
        st.type = PACKET_CALL_STATE;
        st.data.call_state.call_id = call->call_id;
        st.data.call_state.user_id = hub->users[conn->user_index].id;
        st.data.call_state.is_muted = p->data.call_media_state.is_muted;
        st.data.call_state.has_video = p->data.call_media_state.has_video;
        st.data.call_state.is_speaking = p->data.call_media_state.is_speaking;
        hub_send(peer, &st);
    }
    return ERR_OK;
}

static void hub_huddle_on_conn_close(Hub *hub, const HubConn *conn);
static void hub_huddle_cleanup_all(Hub *hub);

void hub_call_on_conn_close(Hub *hub, const HubConn *conn) {
    if (conn == NULL || conn->is_data) {
        return;
    }
    if (hub->calls != NULL) {
        for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
            HubCall *c = &hub->calls[i];
            if (!c->is_active) {
                continue;
            }
            bool was_caller = c->caller_conn_serial == conn->serial;
            bool was_callee = c->is_answered && c->callee_conn_serial == conn->serial;
            if (was_caller || was_callee) {
                uint64_t by_id = (conn->user_index >= 0) ? hub->users[conn->user_index].id : 0u;
                hub_call_notify_ended(hub, c, by_id, PROTO_CALL_END_DROPPED, conn->serial);
                hub_call_clear(c);
            }
        }
    }
    hub_huddle_on_conn_close(hub, conn);
}

void hub_call_check_deadlines(Hub *hub, int64_t now) {
    if (hub->calls == NULL) {
        return;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        HubCall *c = &hub->calls[i];
        if (c->is_active && !c->is_answered && now >= c->ring_deadline_ms) {
            hub_call_notify_ended(hub, c, 0, PROTO_CALL_END_TIMEOUT, 0);
            hub_call_clear(c);
        }
    }
}

int64_t hub_call_next_deadline(const Hub *hub) {
    int64_t earliest = INT64_MAX;
    if (hub->calls == NULL) {
        return earliest;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        const HubCall *c = &hub->calls[i];
        if (c->is_active && !c->is_answered && c->ring_deadline_ms < earliest) {
            earliest = c->ring_deadline_ms;
        }
    }
    return earliest;
}

void hub_call_cleanup_all(Hub *hub) {
    if (hub->calls != NULL) {
        for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
            if (hub->calls[i].is_active) {
                hub_call_clear(&hub->calls[i]);
            }
        }
    }
    hub_huddle_cleanup_all(hub);
}

// ===========================================================================
// Part 19: Group Huddles (drop-in channel rooms + SFU signaling)
// ===========================================================================

static HubHuddle *hub_huddle_find_by_id(Hub *hub, uint64_t huddle_id) {
    if (hub->huddles == NULL || huddle_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (hub->huddles[i].is_active && hub->huddles[i].huddle_id == huddle_id) {
            return &hub->huddles[i];
        }
    }
    return NULL;
}

static HubHuddle *hub_huddle_find_by_channel(Hub *hub, uint64_t channel_id) {
    if (hub->huddles == NULL || channel_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (hub->huddles[i].is_active && hub->huddles[i].channel_id == channel_id) {
            return &hub->huddles[i];
        }
    }
    return NULL;
}

static HubHuddle *hub_huddle_alloc(Hub *hub) {
    if (hub->huddles == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (!hub->huddles[i].is_active) {
            memset(&hub->huddles[i], 0, sizeof(hub->huddles[i]));
            return &hub->huddles[i];
        }
    }
    return NULL;
}

static void hub_huddle_clear(HubHuddle *h) {
    for (uint8_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        crypto_wipe(h->participants[i].relay_token, sizeof(h->participants[i].relay_token));
    }
    memset(h, 0, sizeof(*h));
}

static HubHuddleParticipant *hub_huddle_find_participant_by_conn(HubHuddle *h, uint64_t serial) {
    for (uint8_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        if (h->participants[i].is_active && h->participants[i].conn_serial == serial) {
            return &h->participants[i];
        }
    }
    return NULL;
}

static HubHuddleParticipant *hub_huddle_find_participant_by_user(HubHuddle *h, uint64_t user_id) {
    for (uint8_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        if (h->participants[i].is_active && h->participants[i].user_id == user_id) {
            return &h->participants[i];
        }
    }
    return NULL;
}

static void hub_huddle_fill_packet(const Hub *hub, const HubHuddle *h, const HubConn *target_conn,
                                   Packet *out) {
    memset(out, 0, sizeof(*out));
    out->type = PACKET_HUDDLE_PARTICIPANTS;
    out->data.huddle_participants.channel_id = h->channel_id;
    out->data.huddle_participants.thread_id = h->thread_id;
    uint8_t count = 0;
    for (uint8_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        const HubHuddleParticipant *p = &h->participants[i];
        if (!p->is_active) {
            continue;
        }
        ProtoHuddleMember *dst = &out->data.huddle_participants.members[count++];
        dst->user_id = p->user_id;
        dst->state_flags = p->state_flags;
        memcpy(dst->media_pubkey, p->media_pubkey, PROTO_KEY_BYTES);
        if (target_conn != NULL && p->conn_serial == target_conn->serial) {
            out->data.huddle_participants.relay_udp_port = hub->udp_port;
            memcpy(out->data.huddle_participants.relay_token, p->relay_token, PROTO_RELAY_TOKEN_BYTES);
        }
    }
    out->data.huddle_participants.count = count;
    out->data.huddle_participants.huddle_id = (count > 0) ? h->huddle_id : 0u;
}

static void hub_huddle_broadcast_participants(Hub *hub, const HubHuddle *h) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *c = hub->conns[i];
        if (!hub_call_conn_is_chat(c) || !hub_is_member(hub, c->user_index, h->channel_index)) {
            continue;
        }
        Packet pkt;
        hub_huddle_fill_packet(hub, h, c, &pkt);
        hub_send(c, &pkt);
    }
}

static ErrCode hub_huddle_add_member(Hub *hub, HubHuddle *h, HubConn *conn, bool want_video,
                                     const uint8_t media_pubkey[PROTO_KEY_BYTES]) {
    uint64_t user_id = hub->users[conn->user_index].id;
    // If this user is already in the huddle (e.g. re-joining from same/new tab), update slot.
    HubHuddleParticipant *slot = hub_huddle_find_participant_by_user(h, user_id);
    if (slot == NULL) {
        for (uint8_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
            if (!h->participants[i].is_active) {
                slot = &h->participants[i];
                break;
            }
        }
        if (slot == NULL) {
            return ERR_LIMIT_REACHED;
        }
        memset(slot, 0, sizeof(*slot));
        slot->is_active = true;
        h->participant_count++;
    } else {
        crypto_wipe(slot->relay_token, sizeof(slot->relay_token));
        slot->has_udp = false;
    }
    slot->user_index = conn->user_index;
    slot->user_id = user_id;
    slot->conn_serial = conn->serial;
    slot->state_flags = want_video ? (uint8_t)PROTO_HUDDLE_VIDEO : 0u;
    memcpy(slot->media_pubkey, media_pubkey, PROTO_KEY_BYTES);
    crypto_random_bytes(slot->relay_token, PROTO_RELAY_TOKEN_BYTES);
    slot->rate_window_start_ms = 0;
    slot->rate_window_bytes = 0;
    slot->dropped_packets = 0;
    return ERR_OK;
}

static void hub_huddle_remove_participant(Hub *hub, HubHuddle *h, HubHuddleParticipant *slot) {
    crypto_wipe(slot->relay_token, sizeof(slot->relay_token));
    memset(slot, 0, sizeof(*slot));
    if (h->participant_count > 0) {
        h->participant_count--;
    }
    hub_huddle_broadcast_participants(hub, h);
    if (h->participant_count == 0) {
        hub_huddle_clear(h);
    }
}

ErrCode hub_handle_huddle_start(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.huddle_start.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    const HubChannel *channel = &hub->channels[ch];
    if (channel->is_dm && channel->dm_user_ids[0] == channel->dm_user_ids[1]) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    HubHuddle *h = hub_huddle_find_by_channel(hub, channel_id);
    if (h == NULL) {
        h = hub_huddle_alloc(hub);
        if (h == NULL) {
            hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
            return ERR_OK;
        }
        h->is_active = true;
        h->huddle_id = ++hub->next_call_id;
        h->channel_id = channel_id;
        h->channel_index = ch;
        h->thread_id = p->data.huddle_start.thread_id;
    } else if (h->thread_id == 0 && p->data.huddle_start.thread_id != 0) {
        h->thread_id = p->data.huddle_start.thread_id;
    }
    ErrCode err = hub_huddle_add_member(hub, h, conn, p->data.huddle_start.want_video,
                                        p->data.huddle_start.media_pubkey);
    if (err != ERR_OK) {
        if (h->participant_count == 0) {
            hub_huddle_clear(h);
        }
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
        return ERR_OK;
    }
    hub_huddle_broadcast_participants(hub, h);
    return ERR_OK;
}

ErrCode hub_handle_huddle_join(Hub *hub, HubConn *conn, const Packet *p) {
    HubHuddle *h = hub_huddle_find_by_id(hub, p->data.huddle_join.huddle_id);
    if (h == NULL) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_CALL, 0);
        return ERR_OK;
    }
    if (!hub_is_member(hub, conn->user_index, h->channel_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, h->channel_id);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, h->channel_id)) {
        return ERR_OK;
    }
    ErrCode err = hub_huddle_add_member(hub, h, conn, p->data.huddle_join.want_video,
                                        p->data.huddle_join.media_pubkey);
    if (err != ERR_OK) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, h->channel_id);
        return ERR_OK;
    }
    hub_huddle_broadcast_participants(hub, h);
    return ERR_OK;
}

ErrCode hub_handle_huddle_leave(Hub *hub, HubConn *conn, const Packet *p) {
    HubHuddle *h = hub_huddle_find_by_id(hub, p->data.huddle_leave.huddle_id);
    if (h == NULL) {
        return ERR_OK;  // Idempotent.
    }
    HubHuddleParticipant *slot = hub_huddle_find_participant_by_conn(h, conn->serial);
    if (slot == NULL) {
        slot = hub_huddle_find_participant_by_user(h, hub->users[conn->user_index].id);
    }
    if (slot == NULL) {
        return ERR_OK;
    }
    hub_huddle_remove_participant(hub, h, slot);
    return ERR_OK;
}

ErrCode hub_handle_huddle_state(Hub *hub, HubConn *conn, const Packet *p) {
    HubHuddle *h = hub_huddle_find_by_id(hub, p->data.huddle_state.huddle_id);
    if (h == NULL) {
        return ERR_OK;
    }
    HubHuddleParticipant *slot = hub_huddle_find_participant_by_conn(h, conn->serial);
    if (slot == NULL) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, h->channel_id);
        return ERR_OK;
    }
    slot->state_flags = p->data.huddle_state.state_flags;
    if (p->data.huddle_state.thread_id != 0 && h->thread_id == 0) {
        h->thread_id = p->data.huddle_state.thread_id;
    }
    Packet st = {0};
    st.type = PACKET_HUDDLE_STATE;
    st.data.huddle_state.huddle_id = h->huddle_id;
    st.data.huddle_state.user_id = slot->user_id;
    st.data.huddle_state.thread_id = h->thread_id;
    st.data.huddle_state.state_flags = slot->state_flags;
    for (uint8_t i = 0; i < PROTO_HUDDLE_MAX_PARTICIPANTS; i++) {
        if (!h->participants[i].is_active) {
            continue;
        }
        HubConn *dst = hub_find_conn_by_serial(hub, h->participants[i].conn_serial);
        if (hub_call_conn_is_chat(dst)) {
            hub_send(dst, &st);
        }
    }
    return ERR_OK;
}

ErrCode hub_handle_huddle_key(Hub *hub, HubConn *conn, const Packet *p) {
    HubHuddle *h = hub_huddle_find_by_id(hub, p->data.huddle_key.huddle_id);
    if (h == NULL) {
        return ERR_OK;
    }
    HubHuddleParticipant *sender = hub_huddle_find_participant_by_conn(h, conn->serial);
    if (sender == NULL) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, h->channel_id);
        return ERR_OK;
    }
    HubHuddleParticipant *recipient =
        hub_huddle_find_participant_by_user(h, p->data.huddle_key.peer_user_id);
    if (recipient == NULL || recipient->conn_serial == conn->serial) {
        return ERR_OK;  // Recipient may have just left.
    }
    HubConn *dst = hub_find_conn_by_serial(hub, recipient->conn_serial);
    if (!hub_call_conn_is_chat(dst)) {
        return ERR_OK;
    }
    Packet fwd = *p;
    fwd.data.huddle_key.peer_user_id = sender->user_id;  // Authoritative sender id.
    hub_send(dst, &fwd);
    return ERR_OK;
}

void hub_boot_huddles(Hub *hub, HubConn *conn) {
    if (hub->huddles == NULL) {
        conn->boot_phase = BOOT_DONE;
        return;
    }
    while (conn->boot_i < HUB_MAX_HUDDLES && hub_boot_has_room(conn)) {
        const HubHuddle *h = &hub->huddles[conn->boot_i];
        conn->boot_i++;
        if (h->is_active && h->participant_count > 0 &&
            hub_is_member(hub, conn->user_index, h->channel_index)) {
            Packet pkt;
            hub_huddle_fill_packet(hub, h, NULL, &pkt);
            hub_send(conn, &pkt);
        }
    }
    if (conn->boot_i >= HUB_MAX_HUDDLES) {
        conn->boot_phase = BOOT_DONE;
    }
}

static void hub_huddle_on_conn_close(Hub *hub, const HubConn *conn) {
    if (hub->huddles == NULL || conn == NULL) {
        return;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        HubHuddle *h = &hub->huddles[i];
        if (!h->is_active) {
            continue;
        }
        HubHuddleParticipant *slot = hub_huddle_find_participant_by_conn(h, conn->serial);
        if (slot != NULL) {
            hub_huddle_remove_participant(hub, h, slot);
        }
    }
}

static void hub_huddle_cleanup_all(Hub *hub) {
    if (hub->huddles == NULL) {
        return;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (hub->huddles[i].is_active) {
            hub_huddle_clear(&hub->huddles[i]);
        }
    }
}
