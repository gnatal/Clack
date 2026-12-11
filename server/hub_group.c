// Part 10: leaving and removing channel members, and relaying Sender Keys.
//
// Security model:
//   * Membership changes are authorized here, on the hub: anyone may leave a
//     #channel they belong to (except the default one), and only a channel's
//     creator may remove someone else. DMs never change membership.
//   * Sender Keys are opaque ciphertext sealed pairwise between two members
//     (documentation/sender_keys.md). The hub checks that sender and recipient
//     are both members, stores the blob for offline recipients, and forwards
//     it. It can never read a chain key.
//   * A removed member stops receiving fan-out and SYNC immediately (the
//     membership bit is cleared before anyone is told), and every remaining
//     member is told so their clients rotate their own Sender Keys.

#include <string.h>

#include "core/log.h"
#include "hub_internal.h"

static const RateLimit HUB_SENDER_KEY_RATE = {
    .burst = HUB_SENDER_KEY_BURST,
    .per_second = HUB_SENDER_KEY_PER_SECOND,
};

static bool hub_is_default_channel(const HubChannel *channel) {
    StrSlice name = str_make(channel->name, channel->name_len);
    return str_equals(name, str_from_cstr(HUB_DEFAULT_CHANNEL));
}

// Removes the membership in the database and memory, stops live delivery to
// the user's connections, and tells the remaining members and the user.
ErrCode hub_remove_member(Hub *hub, int32_t channel_index, int32_t user_index, uint64_t by_user_id) {
    HubChannel *channel = &hub->channels[channel_index];
    HubUser *user = &hub->users[user_index];
    ErrCode err = sdb_remove_member(hub->db, channel->id, user->id);
    if (err == ERR_OK) {
        err = sdb_delete_member_cursor(hub->db, channel->id, user->id);  // Part 14A.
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
    hub_send_to_members(hub, channel_index, &left);  // The remaining members.
    hub_send_to_user(hub, user_index, &left);        // And the one who is gone.
    LOG_INFO("user %llu left channel %llu", (unsigned long long)user->id, (unsigned long long)channel->id);
    if (channel->is_shared && !user->is_remote) {
        hub_fed_on_member(hub, channel_index, user_index, false);  // Part 16: their hub stops relaying.
    }
    // Part 16: documents written from now on need a key the departed member
    // never saw.
    return hub_note_departure(hub, channel_index);
}

// The #channel the connection's user may change membership in, or -1 (an
// error has been sent). Unknown, not-a-member, DM, group DM (Part 16: a
// fixed set; convert it to change members) and #general look alike.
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
    // A key for someone who just left (or never was a member) is dropped
    // quietly: the sender's view of the member list may lag by one event.
    // Part 15: a key addressed to oneself reaches the account's other
    // devices (they share the identity) and waits in the mailbox for a
    // device linked later.
    if (recipient < 0 || !hub_is_member(hub, recipient, ch)) {
        return ERR_OK;
    }
    ByteSlice ct = p->data.send_sender_key.ciphertext;
    uint32_t epoch = p->data.send_sender_key.epoch;
    if (hub->users[recipient].is_remote) {
        // Part 16: their hub keeps the mailbox and delivers it.
        hub_fed_on_sender_key(hub, ch, conn->user_index, recipient, epoch, ct);
        return ERR_OK;
    }
    ErrCode err = sdb_put_sender_key(hub->db, channel_id, sender->id, hub->users[recipient].id, epoch, ct,
                                     hub_wall_clock_ms(), HUB_SENDER_KEY_KEEP_EPOCHS);
    if (err != ERR_OK) {
        return err;  // Storage failure: drop the connection, keep serving others.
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
