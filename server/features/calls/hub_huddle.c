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

static HubHuddle *hub_huddle_find_by_id(Hub *hub, uint64_t huddle_id) {
    if (hub->call.huddles == NULL || huddle_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (hub->call.huddles[i].is_active && hub->call.huddles[i].huddle_id == huddle_id) {
            return &hub->call.huddles[i];
        }
    }
    return NULL;
}

static HubHuddle *hub_huddle_find_by_channel(Hub *hub, uint64_t channel_id) {
    if (hub->call.huddles == NULL || channel_id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (hub->call.huddles[i].is_active && hub->call.huddles[i].channel_id == channel_id) {
            return &hub->call.huddles[i];
        }
    }
    return NULL;
}

static HubHuddle *hub_huddle_alloc(Hub *hub) {
    if (hub->call.huddles == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (!hub->call.huddles[i].is_active) {
            memset(&hub->call.huddles[i], 0, sizeof(hub->call.huddles[i]));
            return &hub->call.huddles[i];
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
            out->data.huddle_participants.relay_udp_port = hub->call.udp_port;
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
        h->huddle_id = ++hub->call.next_call_id;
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
        return ERR_OK;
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
        return ERR_OK;
    }
    HubConn *dst = hub_find_conn_by_serial(hub, recipient->conn_serial);
    if (!hub_call_conn_is_chat(dst)) {
        return ERR_OK;
    }
    Packet fwd = *p;
    fwd.data.huddle_key.peer_user_id = sender->user_id;
    hub_send(dst, &fwd);
    return ERR_OK;
}

void hub_boot_huddles(Hub *hub, HubConn *conn) {
    if (hub->call.huddles == NULL) {
        conn->boot_phase = BOOT_DONE;
        return;
    }
    while (conn->boot_i < HUB_MAX_HUDDLES && hub_boot_has_room(conn)) {
        const HubHuddle *h = &hub->call.huddles[conn->boot_i];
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

void hub_huddle_on_conn_close(Hub *hub, const HubConn *conn) {
    if (hub->call.huddles == NULL || conn == NULL) {
        return;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        HubHuddle *h = &hub->call.huddles[i];
        if (!h->is_active) {
            continue;
        }
        HubHuddleParticipant *slot = hub_huddle_find_participant_by_conn(h, conn->serial);
        if (slot != NULL) {
            hub_huddle_remove_participant(hub, h, slot);
        }
    }
}

void hub_huddle_cleanup_all(Hub *hub) {
    if (hub->call.huddles == NULL) {
        return;
    }
    for (uint32_t i = 0; i < HUB_MAX_HUDDLES; i++) {
        if (hub->call.huddles[i].is_active) {
            hub_huddle_clear(&hub->call.huddles[i]);
        }
    }
}
