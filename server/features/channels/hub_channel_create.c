#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "hub/hub_ctx.h"
#include "features/channels/channels_api.h"
#include "features/auth/auth_api.h"
#include "enterprise/moderation_api.h"
#include "features/channels/db_channels.h"

static ErrCode hub_add_member(Hub *hub, int32_t channel_index, int32_t user_index) {
    ErrCode err = sdb_insert_member(hub->db, hub->channels[channel_index].id,
                                    hub->users[user_index].id, hub_wall_clock_ms());
    if (err == ERR_OK) {
        hub_set_membership(hub, channel_index, user_index, true);
    }
    return err;
}

ErrCode hub_handle_create_channel(Hub *hub, HubConn *conn, const Packet *p) {
    StrSlice name = p->data.create_channel.name;
    if (hub_user_is_guest(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    if (hub_find_channel_by_name(hub, name) >= 0) {
        hub_send_error(conn, PROTO_ERR_CHANNEL_EXISTS, 0);
        return ERR_OK;
    }
    if (hub->channel_count >= HUB_MAX_CHANNELS) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, 0);
        return ERR_OK;
    }
    uint64_t id = 0;
    int32_t index = -1;
    ProtoVisibility visibility = p->data.create_channel.visibility;
    int64_t now_ms = hub_wall_clock_ms();
    ErrCode err = sdb_insert_channel(hub->db, name, hub->users[conn->user_index].id, (uint8_t)visibility,
                                     now_ms, &id);
    if (err == ERR_OK) {
        err = hub_append_channel(hub, id, name, &index);
    }
    if (err == ERR_OK) {
        hub->channels[index].creator_id = hub->users[conn->user_index].id;
        hub->channels[index].visibility = visibility;
        hub->channels[index].created_at_ms = now_ms;
        err = hub_add_member(hub, index, conn->user_index);
    }
    if (err != ERR_OK) {
        return err;
    }
    Packet channel = hub_channel_packet(hub, &hub->channels[index]);
    hub_send_to_user(hub, conn->user_index, &channel);
    Packet member = hub_member_packet(hub, index, conn->user_index);
    hub_send_to_user(hub, conn->user_index, &member);
    return ERR_OK;
}

ErrCode hub_handle_invite(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.invite.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    bool is_fixed = ch >= 0 && (hub->channels[ch].is_dm || hub->channels[ch].is_group_dm);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch) || is_fixed ||
        hub_user_is_guest(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    int32_t target = hub_find_user_by_name(hub, p->data.invite.user_name);
    if (target < 0) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_USER, channel_id);
        return ERR_OK;
    }
    if (hub_is_member(hub, target, ch)) {
        return ERR_OK;
    }
    if (hub_barrier_blocks_channel(hub, ch, target)) {
        hub_send_error(conn, PROTO_ERR_INFO_BARRIER, channel_id);
        return ERR_OK;
    }
    ProtoGuestKind guest = hub->users[target].guest_kind;
    bool is_creator = hub->channels[ch].creator_id == hub->users[conn->user_index].id;
    if (guest == PROTO_GUEST_SINGLE || (guest == PROTO_GUEST_MULTI && !is_creator)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    return hub_join_member(hub, ch, target);
}

ErrCode hub_handle_open_dm(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t target = hub_find_user_by_id(hub, p->data.open_dm.user_id);
    if (target < 0 || !hub_user_can_see(hub, conn->user_index, target)) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_USER, 0);
        return ERR_OK;
    }
    if (target != conn->user_index && hub_barrier_blocks(hub, conn->user_index, target)) {
        hub_send_error(conn, PROTO_ERR_INFO_BARRIER, 0);
        return ERR_OK;
    }
    uint64_t self_id = hub->users[conn->user_index].id;
    int32_t existing = hub_find_dm(hub, self_id, hub->users[target].id);
    if (existing >= 0) {
        Packet channel = hub_channel_packet(hub, &hub->channels[existing]);
        hub_send(conn, &channel);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    if (hub->channel_count >= HUB_MAX_CHANNELS) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, 0);
        return ERR_OK;
    }
    uint64_t other_id = hub->users[target].id;
    uint64_t lo = (self_id < other_id) ? self_id : other_id;
    uint64_t hi = (self_id < other_id) ? other_id : self_id;
    uint64_t id = 0;
    int32_t index = -1;
    ErrCode err = sdb_insert_dm_channel(hub->db, lo, hi, self_id, hub_wall_clock_ms(), &id);
    if (err == ERR_OK) {
        err = hub_append_dm_channel(hub, id, lo, hi, &index);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub->channels[index].created_at_ms = hub_wall_clock_ms();
    hub_set_membership(hub, index, conn->user_index, true);
    hub_set_membership(hub, index, target, true);
    hub_introduce_channel(hub, index, conn->user_index);
    if (target != conn->user_index) {
        hub_introduce_channel(hub, index, target);
    }
    return ERR_OK;
}
