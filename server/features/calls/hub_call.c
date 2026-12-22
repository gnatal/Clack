#include <errno.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/media_crypto.h"
#include "hub/hub_ctx.h"
#include "features/channels/channels_api.h"
#include "features/calls/calls_api.h"
#include "features/calls/calls_internal.h"
#include "platform/plat_net.h"
#include "net/call_wire.h"

bool hub_call_conn_is_chat(const HubConn *conn) {
    return conn != NULL && conn->user_index >= 0 && !conn->should_close && !conn->is_data;
}

static HubCall *hub_call_find(Hub *hub, uint64_t call_id) {
    if (hub->call.calls == NULL || call_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        if (hub->call.calls[i].is_active && hub->call.calls[i].call_id == call_id) {
            return &hub->call.calls[i];
        }
    }
    return NULL;
}

static HubCall *hub_call_alloc(Hub *hub) {
    if (hub->call.calls == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        if (!hub->call.calls[i].is_active) {
            memset(&hub->call.calls[i], 0, sizeof(hub->call.calls[i]));
            return &hub->call.calls[i];
        }
    }
    return NULL;
}

static bool hub_user_in_call(const Hub *hub, int32_t user_index) {
    if (hub->call.calls == NULL || user_index < 0) {
        return false;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        const HubCall *c = &hub->call.calls[i];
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

static ProtoError hub_call_find_targets(const Hub *hub, int32_t ch, int32_t caller_idx,
                                        int32_t *out_dm_callee) {
    const HubChannel *channel = &hub->channels[ch];
    if (channel->is_dm) {
        uint64_t self_id = hub->users[caller_idx].id;
        if (channel->dm_user_ids[0] == channel->dm_user_ids[1]) {
            return PROTO_ERR_FORBIDDEN;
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

static bool hub_call_start_allowed(Hub *hub, HubConn *conn, uint64_t channel_id, int32_t *out_ch,
                                   int32_t *out_callee) {
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return false;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || !hub_take_token(hub, conn, channel_id)) {
        return false;
    }
    if (hub_user_in_call(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_CALL_BUSY, channel_id);
        return false;
    }
    ProtoError target_err = hub_call_find_targets(hub, ch, conn->user_index, out_callee);
    if (target_err != (ProtoError)0) {
        hub_send_error(conn, target_err, channel_id);
        return false;
    }
    *out_ch = ch;
    return true;
}

static void hub_call_fill_caller(Hub *hub, HubCall *call, const HubConn *conn, const Packet *p, int32_t ch,
                                 int32_t callee) {
    call->is_active = true;
    call->call_id = ++hub->call.next_call_id;
    call->channel_id = p->data.call_start.channel_id;
    call->channel_index = ch;
    call->caller_user_index = conn->user_index;
    call->caller_conn_serial = conn->serial;
    call->callee_user_index = callee;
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
}

static Packet hub_call_ring_packet(const Hub *hub, const HubCall *call) {
    Packet ring = {0};
    ring.type = PACKET_CALL_RING;
    ring.data.call_ring.call_id = call->call_id;
    ring.data.call_ring.channel_id = call->channel_id;
    ring.data.call_ring.caller_id = hub->users[call->caller_user_index].id;
    ring.data.call_ring.want_video = call->want_video;
    ring.data.call_ring.relay_only = call->caller_relay_only;
    memcpy(ring.data.call_ring.media_pubkey, call->caller_pubkey, PROTO_KEY_BYTES);
    ring.data.call_ring.relay_udp_port = hub->call.udp_port;
    memcpy(ring.data.call_ring.relay_token, call->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
    return ring;
}

static void hub_call_send_rings(Hub *hub, HubConn *conn, const HubCall *call) {
    Packet to_caller = hub_call_ring_packet(hub, call);
    hub_send(conn, &to_caller);
    Packet ring = to_caller;
    ring.data.call_ring.peer_ip_be = call->caller_relay_only ? 0u : call->caller_ip_be;
    ring.data.call_ring.peer_udp_port = call->caller_relay_only ? 0u : call->caller_udp_port;
    memcpy(ring.data.call_ring.relay_token, call->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
    if (call->callee_user_index >= 0) {
        hub_call_send_to_user(hub, call->callee_user_index, &ring);
        return;
    }
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *c = hub->conns[i];
        if (hub_call_conn_is_chat(c) && c->user_index != conn->user_index &&
            hub_is_member(hub, c->user_index, call->channel_index) && !hub_user_in_call(hub, c->user_index)) {
            hub_send(c, &ring);
        }
    }
}

ErrCode hub_handle_call_start(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.call_start.channel_id;
    int32_t ch = -1;
    int32_t callee = -1;
    if (!hub_call_start_allowed(hub, conn, channel_id, &ch, &callee)) {
        return ERR_OK;
    }
    HubCall *call = hub_call_alloc(hub);
    if (call == NULL) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
        return ERR_OK;
    }
    hub_call_fill_caller(hub, call, conn, p, ch, callee);
    hub_call_send_rings(hub, conn, call);
    return ERR_OK;
}

static bool hub_call_accept_allowed(Hub *hub, HubConn *conn, const HubCall *call) {
    bool is_allowed = conn->user_index != call->caller_user_index &&
                      hub_is_member(hub, conn->user_index, call->channel_index) &&
                      (call->callee_user_index < 0 || call->callee_user_index == conn->user_index);
    if (!is_allowed) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, call->channel_id);
        return false;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        const HubCall *other = &hub->call.calls[i];
        if (other->is_active && other != call &&
            (other->caller_user_index == conn->user_index || other->callee_user_index == conn->user_index)) {
            hub_send_error(conn, PROTO_ERR_CALL_BUSY, call->channel_id);
            return false;
        }
    }
    return true;
}

static void hub_call_dismiss_others(Hub *hub, const HubConn *conn, const HubCall *call) {
    Packet dismiss = {0};
    dismiss.type = PACKET_CALL_ENDED;
    dismiss.data.call_ended.call_id = call->call_id;
    dismiss.data.call_ended.by_user_id = hub->users[conn->user_index].id;
    dismiss.data.call_ended.reason = PROTO_CALL_END_NORMAL;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *c = hub->conns[i];
        if (hub_call_conn_is_chat(c) && c->user_index != call->caller_user_index && c->serial != conn->serial &&
            hub_is_member(hub, c->user_index, call->channel_index)) {
            hub_send(c, &dismiss);
        }
    }
}

static Packet hub_call_answered_packet(const Hub *hub, const HubCall *call, bool is_relay) {
    Packet ans = {0};
    ans.type = PACKET_CALL_ANSWERED;
    ans.data.call_answered.call_id = call->call_id;
    ans.data.call_answered.callee_id = hub->users[call->callee_user_index].id;
    ans.data.call_answered.relay_only = is_relay;
    ans.data.call_answered.relay_udp_port = hub->call.udp_port;
    return ans;
}

static void hub_call_answer_caller(Hub *hub, const HubCall *call, const HubConn *conn, const Packet *p,
                                   bool is_relay) {
    HubConn *caller = hub_find_conn_by_serial(hub, call->caller_conn_serial);
    if (!hub_call_conn_is_chat(caller)) {
        return;
    }
    Packet ans = hub_call_answered_packet(hub, call, is_relay);
    ans.data.call_answered.want_video = p->data.call_accept.want_video;
    memcpy(ans.data.call_answered.media_pubkey, p->data.call_accept.media_pubkey, PROTO_KEY_BYTES);
    if (!is_relay) {
        ans.data.call_answered.peer_ip_be = (p->data.call_accept.local_ip_be != 0) ? p->data.call_accept.local_ip_be
                                                                                   : hub_conn_observed_ip_be(conn);
        ans.data.call_answered.peer_udp_port = p->data.call_accept.udp_port;
    }
    memcpy(ans.data.call_answered.relay_token, call->caller_relay_token, PROTO_RELAY_TOKEN_BYTES);
    hub_send(caller, &ans);
}

static void hub_call_confirm_callee(Hub *hub, const HubCall *call, HubConn *conn, bool is_relay) {
    Packet confirm = hub_call_answered_packet(hub, call, is_relay);
    confirm.data.call_answered.want_video = call->want_video;
    memcpy(confirm.data.call_answered.media_pubkey, call->caller_pubkey, PROTO_KEY_BYTES);
    confirm.data.call_answered.peer_ip_be = is_relay ? 0u : call->caller_ip_be;
    confirm.data.call_answered.peer_udp_port = is_relay ? 0u : call->caller_udp_port;
    memcpy(confirm.data.call_answered.relay_token, call->callee_relay_token, PROTO_RELAY_TOKEN_BYTES);
    hub_send(conn, &confirm);
}

ErrCode hub_handle_call_accept(Hub *hub, HubConn *conn, const Packet *p) {
    HubCall *call = hub_call_find(hub, p->data.call_accept.call_id);
    if (call == NULL || call->is_answered) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_CALL, 0);
        return ERR_OK;
    }
    if (!hub_call_accept_allowed(hub, conn, call)) {
        return ERR_OK;
    }
    if (call->callee_user_index < 0) {
        hub_call_dismiss_others(hub, conn, call);
    }
    call->is_answered = true;
    call->callee_user_index = conn->user_index;
    call->callee_conn_serial = conn->serial;
    call->callee_relay_only = p->data.call_accept.relay_only;
    bool is_relay = call->caller_relay_only || call->callee_relay_only;
    hub_call_answer_caller(hub, call, conn, p, is_relay);
    hub_call_confirm_callee(hub, call, conn, is_relay);
    return ERR_OK;
}

ErrCode hub_handle_call_hangup(Hub *hub, HubConn *conn, const Packet *p) {
    HubCall *call = hub_call_find(hub, p->data.call_hangup.call_id);
    if (call == NULL) {
        return ERR_OK;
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
    if (conn == NULL || conn->is_data) {
        return;
    }
    if (hub->call.calls != NULL) {
        for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
            HubCall *c = &hub->call.calls[i];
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
    if (hub->call.calls == NULL) {
        return;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        HubCall *c = &hub->call.calls[i];
        if (c->is_active && !c->is_answered && now >= c->ring_deadline_ms) {
            hub_call_notify_ended(hub, c, 0, PROTO_CALL_END_TIMEOUT, 0);
            hub_call_clear(c);
        }
    }
}

int64_t hub_call_next_deadline(const Hub *hub) {
    int64_t earliest = INT64_MAX;
    if (hub->call.calls == NULL) {
        return earliest;
    }
    for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
        const HubCall *c = &hub->call.calls[i];
        if (c->is_active && !c->is_answered && c->ring_deadline_ms < earliest) {
            earliest = c->ring_deadline_ms;
        }
    }
    return earliest;
}

void hub_call_cleanup_all(Hub *hub) {
    if (hub->call.calls != NULL) {
        for (uint32_t i = 0; i < HUB_MAX_CALLS; i++) {
            if (hub->call.calls[i].is_active) {
                hub_call_clear(&hub->call.calls[i]);
            }
        }
    }
    hub_huddle_cleanup_all(hub);
}
