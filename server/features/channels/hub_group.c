#include <string.h>

#include "core/log.h"
#include "hub/hub_ctx.h"
#include "features/channels/channels_api.h"
#include "enterprise/fed_api.h"
#include "features/channels/db_channels.h"
#include "features/productivity/db_productivity.h"

static const RateLimit HUB_SENDER_KEY_RATE = {
    .burst = HUB_SENDER_KEY_BURST,
    .per_second = HUB_SENDER_KEY_PER_SECOND,
};

static bool hub_is_default_channel(const HubChannel *channel) {
    StrSlice name = str_make(channel->name, channel->name_len);
    return str_equals(name, str_from_cstr(HUB_DEFAULT_CHANNEL));
}

ErrCode hub_remove_member(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t by_user_id) {
    HubChannel *channel = &hub->channels[channel_index];
    HubUser *user = &hub->users[user_index];
    ErrCode err = sdb_remove_member(hub->db, channel->id, user->id);
    if (err == ERR_OK) {
        err = sdb_delete_member_cursor(hub->db, channel->id, user->id);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub_set_membership(hub, channel_index, user_index, false);
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (conn->user_index == user_index) {
            hub_bit_set(conn->synced_bits, (uint32_t)channel_index, false);
        }
    }
    Packet left = {0};
    left.type = PACKET_MEMBER_LEFT;
    left.data.member_left.channel_id = channel->id;
    left.data.member_left.user_id = user->id;
    left.data.member_left.by_user_id = by_user_id;
    hub_send_to_members(hub, channel_index, &left);
    hub_send_to_user(hub, user_index, &left);
    LOG_INFO("user %llu left channel %llu", (unsigned long long)user->id, (unsigned long long)channel->id);
    if (channel->is_shared && !user->is_remote) {
        hub_fed_on_member(hub, channel_index, user_index, false);
    }
    return hub_note_departure(hub, channel_index);
}

static int32_t hub_changeable_channel(Hub *hub, HubConn *conn, uint64_t channel_id) {
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch) || hub->channels[ch].is_dm ||
        hub->channels[ch].is_group_dm || hub_is_default_channel(&hub->channels[ch])) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return -1;
    }
    return ch;
}

ErrCode hub_handle_leave_channel(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.leave_channel.channel_id;
    int32_t ch = hub_changeable_channel(hub, conn, channel_id);
    if (ch < 0 || !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    return hub_remove_member(hub, ch, conn->user_index, 0);
}

ErrCode hub_handle_kick(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.kick.channel_id;
    int32_t ch = hub_changeable_channel(hub, conn, channel_id);
    if (ch < 0) {
        return ERR_OK;
    }
    uint64_t self_id = hub->users[conn->user_index].id;
    if (hub->channels[ch].creator_id != self_id || p->data.kick.user_id == self_id) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    int32_t target = hub_find_user_by_id(hub, p->data.kick.user_id);
    if (target < 0 || !hub_is_member(hub, target, ch)) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_USER, channel_id);
        return ERR_OK;
    }
    return hub_remove_member(hub, ch, target, self_id);
}

static Packet hub_sender_key_packet(uint64_t channel_id, uint64_t sender_id, uint32_t epoch, ByteSlice ct) {
    Packet p = {0};
    p.type = PACKET_SENDER_KEY;
    p.data.sender_key.channel_id = channel_id;
    p.data.sender_key.sender_id = sender_id;
    p.data.sender_key.epoch = epoch;
    p.data.sender_key.ciphertext = ct;
    return p;
}

ErrCode hub_handle_send_sender_key(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.send_sender_key.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch) || hub->channels[ch].is_dm) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    HubUser *sender = &hub->users[conn->user_index];
    if (!rate_bucket_take(&sender->sender_key_bucket, &HUB_SENDER_KEY_RATE, link_now_ms())) {
        hub_send_error(conn, PROTO_ERR_RATE_LIMITED, channel_id);
        return ERR_OK;
    }
    int32_t recipient = hub_find_user_by_id(hub, p->data.send_sender_key.recipient_id);
    if (recipient < 0 || !hub_is_member(hub, recipient, ch)) {
        return ERR_OK;
    }
    ByteSlice ct = p->data.send_sender_key.ciphertext;
    uint32_t epoch = p->data.send_sender_key.epoch;
    if (hub->users[recipient].is_remote) {
        hub_fed_on_sender_key(hub, ch, conn->user_index, recipient, epoch, ct);
        return ERR_OK;
    }
    ErrCode err = sdb_put_sender_key(hub->db, channel_id, sender->id, hub->users[recipient].id, epoch, ct,
                                     hub_wall_clock_ms(), HUB_SENDER_KEY_KEEP_EPOCHS);
    if (err != ERR_OK) {
        return err;
    }
    Packet relay = hub_sender_key_packet(channel_id, sender->id, epoch, ct);
    hub_send_to_user(hub, recipient, &relay);
    return ERR_OK;
}

void hub_boot_sender_keys(Hub *hub, HubConn *conn) {
    uint64_t recipient_id = hub->users[conn->user_index].id;
    while (hub_boot_has_room(conn)) {
        SdbSenderKey key;
        bool found = false;
        ErrCode err = sdb_next_sender_key(hub->db, recipient_id, conn->boot_sender_key_row, &found, &key);
        if (err != ERR_OK || !found) {
            if (err != ERR_OK) {
                LOG_WARN("sender key bootstrap stopped: %s", err_str(err));
            }
            conn->boot_phase = BOOT_CHANNELS;
            conn->boot_i = 0;
            return;
        }
        conn->boot_sender_key_row = key.row_id;
        Packet p = hub_sender_key_packet(key.channel_id, key.sender_id, key.epoch,
                                         bytes_make(key.ciphertext, key.ciphertext_len));
        hub_send(conn, &p);
    }
}
