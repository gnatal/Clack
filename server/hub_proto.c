// Packet handlers, authorization and fan-out for the hub.
//
// Security model: a connection's identity is `conn->user_index`, set only by
// a successful AUTH. No packet carries a "from user" field, so a client can
// never act as someone else. Every channel operation checks membership here,
// on the server, before touching state.

#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

int64_t hub_wall_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

// ===========================================================================
// Outbound helpers
// ===========================================================================

void hub_close_conn_later(HubConn *conn, ErrCode reason) {
    if (!conn->should_close) {
        conn->should_close = true;
        conn->close_reason = reason;
    }
}

void hub_send(HubConn *conn, const Packet *packet) {
    if (conn->should_close) {
        return;
    }
    ErrCode err = link_send_packet(conn->link, packet);
    if (err == ERR_BUFFER_TOO_SMALL) {
        // The client is not reading fast enough. Dropping it is safe: on
        // reconnect it re-syncs every channel and misses nothing.
        hub_close_conn_later(conn, ERR_SLOW_CONSUMER);
    } else if (err != ERR_OK) {
        hub_close_conn_later(conn, err);
    }
}

void hub_send_error(HubConn *conn, ProtoError code, uint64_t channel_id) {
    Packet p = {0};
    p.type = PACKET_ERROR;
    p.data.error.code = code;
    p.data.error.channel_id = channel_id;
    hub_send(conn, &p);
}

static Packet hub_user_packet(const HubUser *user) {
    Packet p = {0};
    p.type = PACKET_USER;
    p.data.user.user_id = user->id;
    p.data.user.is_online = user->online_count > 0;
    p.data.user.name = str_make(user->name, user->name_len);
    return p;
}

static Packet hub_channel_packet(const HubChannel *channel) {
    Packet p = {0};
    p.type = PACKET_CHANNEL;
    p.data.channel.channel_id = channel->id;
    if (channel->is_dm) {
        p.data.channel.kind = PROTO_CHANNEL_DM;
        p.data.channel.dm_user_ids[0] = channel->dm_user_ids[0];
        p.data.channel.dm_user_ids[1] = channel->dm_user_ids[1];
    } else {
        p.data.channel.kind = PROTO_CHANNEL_NAMED;
        p.data.channel.name = str_make(channel->name, channel->name_len);
    }
    return p;
}

static Packet hub_member_packet(const Hub *hub, int32_t channel_index, int32_t user_index) {
    Packet p = {0};
    p.type = PACKET_MEMBER;
    p.data.member.channel_id = hub->channels[channel_index].id;
    p.data.member.user_id = hub->users[user_index].id;
    return p;
}

// Chat connections only: data connections never receive chat traffic.
static bool hub_conn_is_authed(const HubConn *conn) {
    return conn->user_index >= 0 && !conn->should_close && !conn->is_data;
}

void hub_broadcast_user(Hub *hub, int32_t user_index) {
    Packet p = hub_user_packet(&hub->users[user_index]);
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        if (hub_conn_is_authed(hub->conns[i])) {
            hub_send(hub->conns[i], &p);
        }
    }
}

void hub_broadcast(Hub *hub, const Packet *packet) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        if (hub_conn_is_authed(hub->conns[i])) {
            hub_send(hub->conns[i], packet);
        }
    }
}

HubConn *hub_find_conn_by_serial(Hub *hub, uint64_t serial) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        if (hub->conns[i]->serial == serial) {
            return hub->conns[i];
        }
    }
    return NULL;
}

// Sends to every open connection of one user (they may have several).
static void hub_send_to_user(Hub *hub, int32_t user_index, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_authed(conn) && conn->user_index == user_index) {
            hub_send(conn, p);
        }
    }
}

// Sends to every connection whose user belongs to the channel.
static void hub_send_to_members(Hub *hub, int32_t channel_index, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_authed(conn) && hub_is_member(hub, conn->user_index, channel_index)) {
            hub_send(conn, p);
        }
    }
}

// ===========================================================================
// Bootstrap (initial state after AUTH)
// ===========================================================================

static bool hub_boot_has_room(const HubConn *conn) {
    return !conn->should_close &&
           link_tx_free(conn->link) >= HUB_LIVE_RESERVE_BYTES + LINK_MAX_WIRE_PACKET_BYTES;
}

static void hub_boot_users(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->user_count && hub_boot_has_room(conn)) {
        Packet p = hub_user_packet(&hub->users[conn->boot_i]);
        hub_send(conn, &p);
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->user_count) {
        conn->boot_phase = BOOT_PROFILES;
        conn->boot_i = 0;
    }
}

static void hub_boot_channels(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->channel_count && hub_boot_has_room(conn)) {
        int32_t ch = (int32_t)conn->boot_i;
        if (hub_is_member(hub, conn->user_index, ch)) {
            Packet p = hub_channel_packet(&hub->channels[ch]);
            hub_send(conn, &p);
        }
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->channel_count) {
        conn->boot_phase = BOOT_MEMBERS;
        conn->boot_i = 0;
        conn->boot_j = 0;
    }
}

// boot_i walks channels, boot_j walks users within the current channel.
static void hub_boot_members(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->channel_count && hub_boot_has_room(conn)) {
        int32_t ch = (int32_t)conn->boot_i;
        if (!hub_is_member(hub, conn->user_index, ch) || conn->boot_j >= hub->user_count) {
            conn->boot_i++;
            conn->boot_j = 0;
            continue;
        }
        int32_t user = (int32_t)conn->boot_j;
        if (hub_is_member(hub, user, ch)) {
            Packet p = hub_member_packet(hub, ch, user);
            hub_send(conn, &p);
        }
        conn->boot_j++;
    }
    if (conn->boot_i >= hub->channel_count) {
        conn->boot_phase = BOOT_EMOTES;
        conn->boot_i = 0;
    }
}

void hub_pump_bootstrap(Hub *hub, HubConn *conn) {
    if (conn->user_index < 0) {
        return;
    }
    switch (conn->boot_phase) {
    case BOOT_USERS:    hub_boot_users(hub, conn); break;
    case BOOT_PROFILES: hub_boot_profiles(hub, conn); break;
    case BOOT_CHANNELS: hub_boot_channels(hub, conn); break;
    case BOOT_MEMBERS:  hub_boot_members(hub, conn); break;
    case BOOT_EMOTES:   hub_boot_emotes(hub, conn); break;
    case BOOT_DONE:     break;
    }
}

// ===========================================================================
// Channel management
// ===========================================================================

bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id) {
    HubUser *user = &hub->users[conn->user_index];
    if (rate_bucket_take(&user->bucket, &hub->config.user_rate, link_now_ms())) {
        return true;
    }
    hub_send_error(conn, PROTO_ERR_RATE_LIMITED, channel_id);
    return false;
}

// Adds a membership in the database and in memory.
static ErrCode hub_add_member(Hub *hub, int32_t channel_index, int32_t user_index) {
    ErrCode err = sdb_insert_member(hub->db, hub->channels[channel_index].id,
                                    hub->users[user_index].id, hub_wall_clock_ms());
    if (err == ERR_OK) {
        hub_bit_set(hub->users[user_index].channel_bits, (uint32_t)channel_index, true);
    }
    return err;
}

static ErrCode hub_handle_create_channel(Hub *hub, HubConn *conn, const Packet *p) {
    StrSlice name = p->data.create_channel.name;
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
    ErrCode err = sdb_insert_channel(hub->db, name, hub->users[conn->user_index].id,
                                     hub_wall_clock_ms(), &id);
    if (err == ERR_OK) {
        err = hub_append_channel(hub, id, name, &index);
    }
    if (err == ERR_OK) {
        err = hub_add_member(hub, index, conn->user_index);
    }
    if (err != ERR_OK) {
        return err;  // Storage failure: drop the connection, keep serving others.
    }
    Packet channel = hub_channel_packet(&hub->channels[index]);
    hub_send_to_user(hub, conn->user_index, &channel);
    Packet member = hub_member_packet(hub, index, conn->user_index);
    hub_send_to_user(hub, conn->user_index, &member);
    return ERR_OK;
}

// Gives a newly invited user the channel and its full member list.
static void hub_introduce_channel(Hub *hub, int32_t channel_index, int32_t user_index) {
    Packet channel = hub_channel_packet(&hub->channels[channel_index]);
    hub_send_to_user(hub, user_index, &channel);
    for (uint32_t u = 0; u < hub->user_count; u++) {
        if (hub_is_member(hub, (int32_t)u, channel_index)) {
            Packet member = hub_member_packet(hub, channel_index, (int32_t)u);
            hub_send_to_user(hub, user_index, &member);
        }
    }
}

static ErrCode hub_handle_invite(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.invite.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    // "No such channel" and "not a member" get the same answer, so outsiders
    // cannot probe which channel ids exist.
    // A DM stays between its two users: inviting into one is refused alike.
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch) || hub->channels[ch].is_dm) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    int32_t target = hub_find_user_by_name(hub, p->data.invite.user_name);
    if (target < 0) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_USER, channel_id);
        return ERR_OK;
    }
    if (hub_is_member(hub, target, ch)) {
        return ERR_OK;  // Idempotent.
    }
    ErrCode err = hub_add_member(hub, ch, target);
    if (err != ERR_OK) {
        return err;
    }
    hub_introduce_channel(hub, ch, target);
    Packet member = hub_member_packet(hub, ch, target);
    hub_send_to_members(hub, ch, &member);
    return ERR_OK;
}

// Direct messages: any user may open one with any other user (or with
// themselves, for notes). The first OPEN_DM creates it and introduces it to
// both users; later ones only re-announce it to the asker, which is what
// lets their client switch to it.
static ErrCode hub_handle_open_dm(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t target = hub_find_user_by_id(hub, p->data.open_dm.user_id);
    if (target < 0) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_USER, 0);
        return ERR_OK;
    }
    uint64_t self_id = hub->users[conn->user_index].id;
    int32_t existing = hub_find_dm(hub, self_id, hub->users[target].id);
    if (existing >= 0) {
        Packet channel = hub_channel_packet(&hub->channels[existing]);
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
        return err;  // Storage failure: drop the connection, keep serving others.
    }
    hub_bit_set(hub->users[conn->user_index].channel_bits, (uint32_t)index, true);
    hub_bit_set(hub->users[target].channel_bits, (uint32_t)index, true);
    hub_introduce_channel(hub, index, conn->user_index);
    if (target != conn->user_index) {
        hub_introduce_channel(hub, index, target);
    }
    return ERR_OK;
}

// ===========================================================================
// Messages and backfill
// ===========================================================================

static ErrCode hub_handle_send_text(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.send_text.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    // The server's clock and the server's id: clients cannot backdate or
    // reorder history.
    Packet msg = {0};
    msg.type = PACKET_MESSAGE;
    msg.data.message.channel_id = channel_id;
    msg.data.message.author_id = hub->users[conn->user_index].id;
    msg.data.message.sent_at_ms = hub_wall_clock_ms();
    msg.data.message.text = p->data.send_text.text;
    ErrCode err = sdb_insert_message(hub->db, channel_id, msg.data.message.author_id,
                                     msg.data.message.text, NULL, msg.data.message.sent_at_ms,
                                     &msg.data.message.message_id);
    if (err != ERR_OK) {
        return err;
    }
    if (p->data.send_text.client_nonce != 0) {
        Packet ack = {0};
        ack.type = PACKET_MESSAGE_ACK;
        ack.data.message_ack.channel_id = channel_id;
        ack.data.message_ack.client_nonce = p->data.send_text.client_nonce;
        ack.data.message_ack.message_id = msg.data.message.message_id;
        ack.data.message_ack.sent_at_ms = msg.data.message.sent_at_ms;
        hub_send(conn, &ack);
    }
    hub_fan_out_message(hub, ch, &msg);
    return ERR_OK;
}

void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *other = hub->conns[i];
        if (hub_conn_is_authed(other) && hub_is_member(hub, other->user_index, channel_index) &&
            hub_bit_get(other->synced_bits, (uint32_t)channel_index)) {
            hub_send(other, message);
        }
    }
}

typedef struct {
    HubConn *conn;
    size_t budget_bytes;
    size_t used_bytes;
    uint32_t sent;
    uint64_t last_id;
    bool has_more;
} SyncPage;

static bool hub_sync_visit(const SdbMessage *row, void *userdata) {
    SyncPage *page = userdata;
    // Rows that fail validation (a tampered database) are skipped, never sent.
    bool is_valid = row->has_attachment ? proto_caption_is_valid(row->body)
                                        : proto_text_is_valid(row->body);
    if (!is_valid || row->author_id == 0) {
        page->last_id = row->id;
        return true;
    }
    const Attachment *att = row->has_attachment ? &row->attachment : NULL;
    size_t wire = PROTO_FRAME_HEADER_BYTES + proto_message_packet_bytes(row->body.len, att) +
                  CRYPTO_STREAM_ABYTES;
    if (page->sent >= HUB_SYNC_PAGE_MESSAGES || page->used_bytes + wire > page->budget_bytes) {
        page->has_more = true;
        return false;
    }
    Packet p = {0};
    p.type = PACKET_MESSAGE;
    p.data.message.message_id = row->id;
    p.data.message.channel_id = row->channel_id;
    p.data.message.author_id = row->author_id;
    p.data.message.sent_at_ms = row->sent_at_ms;
    p.data.message.text = row->body;
    p.data.message.has_attachment = row->has_attachment;
    if (row->has_attachment) {
        p.data.message.attachment = row->attachment;
    }
    hub_send(page->conn, &p);
    page->used_bytes += wire;
    page->sent++;
    page->last_id = row->id;
    return true;
}

static size_t hub_sync_budget(const HubConn *conn) {
    size_t free_bytes = link_tx_free(conn->link);
    if (free_bytes <= HUB_LIVE_RESERVE_BYTES) {
        return 0;
    }
    size_t budget = free_bytes - HUB_LIVE_RESERVE_BYTES;
    return (budget < HUB_SYNC_PAGE_BYTES) ? budget : HUB_SYNC_PAGE_BYTES;
}

static ErrCode hub_handle_sync(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.sync.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    // Hold live messages back until this sync completes (ordering guarantee).
    hub_bit_set(conn->synced_bits, (uint32_t)ch, false);
    SyncPage page = {.conn = conn, .budget_bytes = hub_sync_budget(conn),
                     .last_id = p->data.sync.after_id};
    // One extra row tells us whether more remain after a full page.
    ErrCode err = sdb_visit_messages_after(hub->db, channel_id, p->data.sync.after_id,
                                           HUB_SYNC_PAGE_MESSAGES + 1u, hub_sync_visit, &page);
    if (err != ERR_OK) {
        return err;
    }
    // Reaction changes follow once every message is out, so a client never
    // hears about a reaction on a message it does not have yet.
    uint64_t reaction_seq = p->data.sync.after_reaction_seq;
    if (!page.has_more) {
        size_t left = (page.budget_bytes > page.used_bytes) ? page.budget_bytes - page.used_bytes : 0u;
        err = hub_sync_reactions(hub, conn, channel_id, reaction_seq, left, &reaction_seq, &page.has_more);
        if (err != ERR_OK) {
            return err;
        }
    }
    Packet done = {0};
    done.type = PACKET_SYNC_DONE;
    done.data.sync_done.channel_id = channel_id;
    done.data.sync_done.up_to_id = page.last_id;
    done.data.sync_done.up_to_reaction_seq = reaction_seq;
    done.data.sync_done.has_more = page.has_more;
    hub_send(conn, &done);
    if (!page.has_more) {
        hub_bit_set(conn->synced_bits, (uint32_t)ch, true);
    }
    return ERR_OK;
}

// ===========================================================================
// Dispatch
// ===========================================================================

ErrCode hub_handle_packet(Hub *hub, HubConn *conn, const Packet *packet) {
    if (conn->should_close) {
        return ERR_OK;  // Already leaving; ignore anything else it sent.
    }
    bool is_auth = (packet->type == PACKET_AUTH);
    // Exactly one AUTH, and it must come first. Nothing may follow it while
    // its password is being checked (the connection is not polled for
    // input then, so this only catches a pipelined packet in the same read).
    if (is_auth != (conn->user_index < 0) || conn->is_auth_pending) {
        return ERR_MALFORMED_PACKET;
    }
    if (conn->is_data) {
        return hub_handle_blob_packet(hub, conn, packet);  // Blob packets only.
    }
    switch (packet->type) {
    case PACKET_AUTH:           return hub_handle_auth(hub, conn, packet);
    case PACKET_CREATE_CHANNEL: return hub_handle_create_channel(hub, conn, packet);
    case PACKET_INVITE:         return hub_handle_invite(hub, conn, packet);
    case PACKET_SEND_TEXT:      return hub_handle_send_text(hub, conn, packet);
    case PACKET_SYNC:           return hub_handle_sync(hub, conn, packet);
    case PACKET_SEND_ATTACHMENT: return hub_handle_send_attachment(hub, conn, packet);
    case PACKET_REACT:          return hub_handle_react(hub, conn, packet);
    case PACKET_EMOTE_ADD:      return hub_handle_emote_add(hub, conn, packet);
    case PACKET_SET_PROFILE:    return hub_handle_set_profile(hub, conn, packet);
    case PACKET_SET_AVATAR:     return hub_handle_set_avatar(hub, conn, packet);
    case PACKET_SIGN_OUT:       return hub_handle_sign_out(hub, conn);
    case PACKET_OPEN_DM:        return hub_handle_open_dm(hub, conn, packet);
    case PACKET_CALL_START:     return hub_handle_call_start(hub, conn, packet);
    case PACKET_CALL_ACCEPT:    return hub_handle_call_accept(hub, conn, packet);
    case PACKET_CALL_HANGUP:    return hub_handle_call_hangup(hub, conn, packet);
    case PACKET_CALL_MEDIA_STATE: return hub_handle_call_media_state(hub, conn, packet);
    case PACKET_BLOB_PUT:
    case PACKET_BLOB_CHUNK:
    case PACKET_BLOB_GET:
        break;  // Blob bytes are only accepted on a data connection.
    case PACKET_WELCOME:
    case PACKET_USER:
    case PACKET_CHANNEL:
    case PACKET_MEMBER:
    case PACKET_MESSAGE:
    case PACKET_SYNC_DONE:
    case PACKET_ERROR:
    case PACKET_BLOB_PUT_READY:
    case PACKET_BLOB_PUT_DONE:
    case PACKET_BLOB_DATA:
    case PACKET_BLOB_ERROR:
    case PACKET_EMOTE:
    case PACKET_REACTION:
    case PACKET_PROFILE:
    case PACKET_CALL_RING:
    case PACKET_CALL_ANSWERED:
    case PACKET_CALL_ENDED:
    case PACKET_CALL_STATE:
    case PACKET_MESSAGE_ACK:
        break;  // Unreachable: the decoder rejects server->client types.
    }
    return ERR_MALFORMED_PACKET;
}
