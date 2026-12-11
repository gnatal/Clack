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

#include <arpa/inet.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"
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
    socklen_t len = sizeof(addr);
    if (getpeername(link_fd(conn->link), (struct sockaddr *)&addr, &len) == 0 &&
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
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return ERR_NET;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(hub->config.is_loopback_only ? INADDR_LOOPBACK : INADDR_ANY);
    // Try matching the TCP port first (nice for firewalls); fall back to OS-chosen.
    addr.sin_port = htons(hub->port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        addr.sin_port = 0;
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            close(fd);
            return ERR_NET;
        }
    }
    socklen_t addr_len = sizeof(addr);
    if (link_set_nonblocking(fd) != ERR_OK ||
        getsockname(fd, (struct sockaddr *)&addr, &addr_len) < 0) {
        close(fd);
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
    ssize_t ignored = sendto(hub->udp_fd, resp, sizeof(resp), 0, (const struct sockaddr *)from,
                             sizeof(*from));
    (void)ignored;
}

static void hub_udp_handle_relay(Hub *hub, uint8_t *buf, size_t len,
                                 const struct sockaddr_in *from) {
    if (hub->calls == NULL) {
        return;
    }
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
                ssize_t ignored = sendto(hub->udp_fd, buf, len, 0,
                                         (const struct sockaddr *)&c->callee_udp_addr,
                                         sizeof(c->callee_udp_addr));
                (void)ignored;
            }
        } else {
            c->callee_udp_addr = *from;
            c->has_callee_udp = true;
            if (len > CALL_UDP_RELAY_HDR_BYTES && c->has_caller_udp) {
                memcpy(&buf[1], c->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
                ssize_t ignored = sendto(hub->udp_fd, buf, len, 0,
                                         (const struct sockaddr *)&c->caller_udp_addr,
                                         sizeof(c->caller_udp_addr));
                (void)ignored;
            }
        }
        return;
    }
}

void hub_call_on_udp_readable(Hub *hub) {
    if (hub->udp_fd < 0) {
        return;
    }
    uint8_t buf[CALL_UDP_MAX_DATAGRAM];
    for (uint32_t i = 0; i < HUB_UDP_BATCH_MAX; i++) {
        struct sockaddr_in from = {0};
        socklen_t from_len = sizeof(from);
        ssize_t n = recvfrom(hub->udp_fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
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

void hub_call_on_conn_close(Hub *hub, const HubConn *conn) {
    if (hub->calls == NULL || conn == NULL || conn->is_data) {
        return;
    }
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
    if (hub->calls == NULL) {
        return;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        if (hub->calls[i].is_active) {
            hub_call_clear(&hub->calls[i]);
        }
    }
}
