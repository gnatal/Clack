// Pins, typing indicators and read cursors (Part 14A, protocol v13).
//
// Security invariants:
//   * Every packet is checked against the sender's channel membership.
//   * Pins are capped per channel (HUB_MAX_PINS_PER_CHANNEL) and may only
//     point at messages the segment log holds in that channel.
//   * TYPING is ephemeral: it is relayed to online members only, never
//     written to the segment log or SQLite, and at most one per connection
//     per HUB_TYPING_INTERVAL_MS is relayed; the rest are dropped silently.
//   * Read cursors never point past the highest message id issued.

#include "core/log.h"
#include "hub_internal.h"

static const RateLimit HUB_READ_CURSOR_RATE = {
    .burst = HUB_READ_CURSOR_BURST,
    .per_second = HUB_READ_CURSOR_PER_SECOND,
};

void hub_productivity_init_conn(HubConn *conn, int64_t now_ms) {
    conn->last_typing_ms = 0;
    rate_bucket_init(&conn->read_cursor_bucket, &HUB_READ_CURSOR_RATE, now_ms);
}

static bool hub_conn_is_chat(const HubConn *conn) {
    return conn->user_index >= 0 && !conn->should_close && !conn->is_data;
}

// The channel index when the connection's user is a member, else -1.
static int32_t hub_member_channel(const Hub *hub, const HubConn *conn, uint64_t channel_id) {
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        return -1;
    }
    return ch;
}

static Packet hub_pin_packet(const SdbPin *pin, bool is_pinned) {
    Packet p = {0};
    p.type = PACKET_PIN_UPDATE;
    p.data.pin_update.channel_id = pin->channel_id;
    p.data.pin_update.message_id = pin->message_id;
    p.data.pin_update.pinned_by = pin->pinned_by;
    p.data.pin_update.pinned_at_ms = pin->pinned_at_ms;
    p.data.pin_update.is_pinned = is_pinned;
    return p;
}

static Packet hub_cursor_packet(const SdbReadCursor *cursor) {
    Packet p = {0};
    p.type = PACKET_READ_CURSOR;
    p.data.read_cursor.channel_id = cursor->channel_id;
    p.data.read_cursor.last_read_message_id = cursor->last_read_id;
    p.data.read_cursor.user_id = cursor->user_id;
    p.data.read_cursor.read_at_ms = cursor->read_at_ms;
    return p;
}

// A message can be pinned when it lives in this channel and is not deleted.
static ErrCode hub_message_is_pinnable(Hub *hub, uint64_t channel_id, uint64_t message_id, bool *out_ok) {
    *out_ok = false;
    if (!seglog_has_message(hub->seglog, channel_id, message_id)) {
        return ERR_OK;
    }
    bool found = false;
    SdbMessageMeta meta = {0};
    ErrCode err = sdb_get_message_meta(hub->db, message_id, &found, &meta);
    if (err != ERR_OK) {
        return err;
    }
    *out_ok = !found || (meta.channel_id == channel_id && !meta.deleted && meta.msg_kind == PROTO_MSG_POST);
    return ERR_OK;
}

static ErrCode hub_add_pin(Hub *hub, HubConn *conn, int32_t ch, const SdbPin *pin) {
    bool is_pinnable = false;
    ErrCode err = hub_message_is_pinnable(hub, pin->channel_id, pin->message_id, &is_pinnable);
    if (err != ERR_OK) {
        return err;
    }
    if (!is_pinnable) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, pin->channel_id);
        return ERR_OK;
    }
    uint32_t count = 0;
    err = sdb_count_pins(hub->db, pin->channel_id, &count);
    if (err != ERR_OK) {
        return err;
    }
    if (count >= HUB_MAX_PINS_PER_CHANNEL) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, pin->channel_id);
        return ERR_OK;
    }
    bool is_added = false;
    err = sdb_add_pin(hub->db, pin, &is_added);
    if (err == ERR_OK && is_added) {
        Packet update = hub_pin_packet(pin, true);
        hub_send_to_members(hub, ch, &update);
    }
    return err;
}

ErrCode hub_handle_pin_set(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.pin_set.channel_id;
    int32_t ch = hub_member_channel(hub, conn, channel_id);
    if (ch < 0) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    SdbPin pin = {0};
    pin.channel_id = channel_id;
    pin.message_id = p->data.pin_set.message_id;
    pin.pinned_by = hub->users[conn->user_index].id;
    pin.pinned_at_ms = hub_wall_clock_ms();
    if (p->data.pin_set.is_pinned) {
        return hub_add_pin(hub, conn, ch, &pin);
    }
    bool is_removed = false;
    ErrCode err = sdb_remove_pin(hub->db, channel_id, pin.message_id, &is_removed);
    if (err == ERR_OK && is_removed) {
        Packet update = hub_pin_packet(&pin, false);
        hub_send_to_members(hub, ch, &update);
    }
    return err;
}

// Ephemeral relay: other users' chat connections in the channel only.
ErrCode hub_handle_typing(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.typing.channel_id;
    int32_t ch = hub_member_channel(hub, conn, channel_id);
    int64_t now = link_now_ms();
    // Non-members and floods are dropped silently: typing is best-effort and
    // an error reply would only amplify the traffic.
    if (ch < 0 || (conn->last_typing_ms != 0 && now - conn->last_typing_ms < HUB_TYPING_INTERVAL_MS)) {
        return ERR_OK;
    }
    conn->last_typing_ms = now;
    Packet relay = {0};
    relay.type = PACKET_TYPING;
    relay.data.typing.channel_id = channel_id;
    relay.data.typing.user_id = hub->users[conn->user_index].id;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *peer = hub->conns[i];
        if (hub_conn_is_chat(peer) && peer->user_index != conn->user_index &&
            hub_is_member(hub, peer->user_index, ch)) {
            hub_send(peer, &relay);
        }
    }
    return ERR_OK;
}

ErrCode hub_handle_read_cursor(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.read_cursor.channel_id;
    int32_t ch = hub_member_channel(hub, conn, channel_id);
    if (ch < 0 || p->data.read_cursor.last_read_message_id > hub->next_message_id) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!rate_bucket_take(&conn->read_cursor_bucket, &HUB_READ_CURSOR_RATE, link_now_ms())) {
        return ERR_OK;  // Clients coalesce cursors; a flood is just dropped.
    }
    SdbReadCursor cursor = {0};
    cursor.channel_id = channel_id;
    cursor.user_id = hub->users[conn->user_index].id;
    cursor.last_read_id = p->data.read_cursor.last_read_message_id;
    cursor.read_at_ms = hub_wall_clock_ms();
    cursor.is_shared = p->data.read_cursor.share_receipt;
    ErrCode err = sdb_set_read_cursor(hub->db, &cursor);
    if (err != ERR_OK) {
        return err;
    }
    Packet update = hub_cursor_packet(&cursor);
    if (cursor.is_shared) {
        hub_send_to_members(hub, ch, &update);  // Includes the user's own devices.
    } else {
        hub_send_to_user(hub, conn->user_index, &update);  // Private: own devices only.
    }
    return ERR_OK;
}

// Moves to the next member channel; true when every channel is done.
static bool hub_boot_next_channel(Hub *hub, HubConn *conn) {
    conn->boot_i++;
    conn->boot_after_id = 0;
    return conn->boot_i >= hub->channel_count;
}

static bool hub_boot_pin_batch(Hub *hub, HubConn *conn) {
    uint64_t channel_id = hub->channels[conn->boot_i].id;
    SdbPin pins[HUB_BOOT_ROW_BATCH];
    uint32_t count = 0;
    ErrCode err = sdb_list_pins(hub->db, channel_id, conn->boot_after_id, pins, HUB_BOOT_ROW_BATCH, &count);
    if (err != ERR_OK) {
        LOG_WARN("pin bootstrap skipped a channel: %s", err_str(err));
    }
    for (uint32_t k = 0; k < count; k++) {
        Packet p = hub_pin_packet(&pins[k], true);
        hub_send(conn, &p);
        conn->boot_after_id = pins[k].message_id;
    }
    return count == HUB_BOOT_ROW_BATCH;  // A full batch: maybe more remain.
}

void hub_boot_pins(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->channel_count && hub_boot_has_room(conn)) {
        bool has_more = hub_is_member(hub, conn->user_index, (int32_t)conn->boot_i) &&
                        hub_boot_pin_batch(hub, conn);
        if (!has_more && hub_boot_next_channel(hub, conn)) {
            break;
        }
    }
    if (conn->boot_i >= hub->channel_count) {
        conn->boot_phase = BOOT_READ_CURSORS;
        conn->boot_i = 0;
        conn->boot_after_id = 0;
    }
}

static bool hub_boot_cursor_batch(Hub *hub, HubConn *conn) {
    uint64_t channel_id = hub->channels[conn->boot_i].id;
    uint64_t viewer_id = hub->users[conn->user_index].id;
    SdbReadCursor cursors[HUB_BOOT_ROW_BATCH];
    uint32_t count = 0;
    ErrCode err = sdb_list_read_cursors(hub->db, channel_id, viewer_id, conn->boot_after_id, cursors,
                                        HUB_BOOT_ROW_BATCH, &count);
    if (err != ERR_OK) {
        LOG_WARN("read cursor bootstrap skipped a channel: %s", err_str(err));
    }
    for (uint32_t k = 0; k < count; k++) {
        Packet p = hub_cursor_packet(&cursors[k]);
        hub_send(conn, &p);
        conn->boot_after_id = cursors[k].user_id;
    }
    return count == HUB_BOOT_ROW_BATCH;
}

void hub_boot_read_cursors(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->channel_count && hub_boot_has_room(conn)) {
        bool has_more = hub_is_member(hub, conn->user_index, (int32_t)conn->boot_i) &&
                        hub_boot_cursor_batch(hub, conn);
        if (!has_more && hub_boot_next_channel(hub, conn)) {
            break;
        }
    }
    if (conn->boot_i >= hub->channel_count) {
        conn->boot_phase = BOOT_EMOTES;
        conn->boot_i = 0;
    }
}
