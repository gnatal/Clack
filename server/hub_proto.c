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
#include "crypto/e2ee.h"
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

void hub_send_raw(HubConn *conn, const ProtoFrameHeader *hdr, ByteSlice encoded_payload) {
    if (conn->should_close) {
        return;
    }
    ErrCode err = link_send_raw_frame(conn->link, hdr, encoded_payload);
    if (err == ERR_BUFFER_TOO_SMALL) {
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

Packet hub_user_packet(const HubUser *user) {
    Packet p = {0};
    p.type = PACKET_USER;
    p.data.user.user_id = user->id;
    p.data.user.presence = (user->online_count > 0) ? user->presence : PROTO_PRESENCE_OFFLINE;
    p.data.user.is_deactivated = user->is_deactivated || user->is_banned;  // Part 21: bans look alike.
    p.data.user.role = hub_user_effective_role(user);
    p.data.user.is_guest = user->guest_kind != PROTO_GUEST_NONE;
    p.data.user.global_id = user->global_id;
    p.data.user.is_remote = user->is_remote;
    p.data.user.name = str_make(user->name, user->name_len);
    return p;
}

Packet hub_member_packet(const Hub *hub, int32_t channel_index, int32_t user_index) {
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
    hub_broadcast_about(hub, user_index, &p);  // Part 16: guests see only some people.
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
void hub_send_to_user(Hub *hub, int32_t user_index, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (hub_conn_is_authed(conn) && conn->user_index == user_index) {
            hub_send(conn, p);
        }
    }
}

// Sends to every connection whose user belongs to the channel.
void hub_send_to_members(Hub *hub, int32_t channel_index, const Packet *p) {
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

bool hub_boot_has_room(const HubConn *conn) {
    return !conn->should_close &&
           link_tx_free(conn->link) >= HUB_LIVE_RESERVE_BYTES + LINK_MAX_WIRE_PACKET_BYTES;
}

static void hub_boot_users(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->user_count && hub_boot_has_room(conn)) {
        if (hub_user_can_see(hub, conn->user_index, (int32_t)conn->boot_i)) {
            Packet p = hub_user_packet(&hub->users[conn->boot_i]);
            hub_send(conn, &p);
        }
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
            Packet p = hub_channel_packet(hub, &hub->channels[ch]);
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
        conn->boot_phase = BOOT_PINS;
        conn->boot_i = 0;
        conn->boot_after_id = 0;
    }
}

Packet hub_identity_packet(const HubUser *user) {
    Packet p = {0};
    p.type = PACKET_IDENTITY_KEY;
    p.data.identity_key.user_id = user->id;
    memcpy(p.data.identity_key.ed25519_pk, user->e2ee_key.ed25519_pk, PROTO_IDENTITY_BYTES);
    memcpy(p.data.identity_key.x25519_pk, user->e2ee_key.x25519_pk, PROTO_KEY_BYTES);
    memcpy(p.data.identity_key.signature, user->e2ee_key.signature, PROTO_SIGNATURE_BYTES);
    return p;
}

static void hub_boot_identities(Hub *hub, HubConn *conn) {
    while (conn->boot_i < hub->user_count && hub_boot_has_room(conn)) {
        const HubUser *user = &hub->users[conn->boot_i];
        if (user->has_e2ee_key && hub_user_can_see(hub, conn->user_index, (int32_t)conn->boot_i)) {
            Packet p = hub_identity_packet(user);
            hub_send(conn, &p);
        }
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->user_count) {
        conn->boot_phase = BOOT_SENDER_KEYS;
        conn->boot_i = 0;
        conn->boot_sender_key_row = 0;
    }
}

void hub_pump_bootstrap(Hub *hub, HubConn *conn) {
    if (conn->user_index < 0) {
        return;
    }
    switch (conn->boot_phase) {
    case BOOT_USERS:      hub_boot_users(hub, conn); break;
    case BOOT_PROFILES:   hub_boot_profiles(hub, conn); break;
    case BOOT_IDENTITIES: hub_boot_identities(hub, conn); break;
    case BOOT_SENDER_KEYS: hub_boot_sender_keys(hub, conn); break;
    case BOOT_CHANNELS:   hub_boot_channels(hub, conn); break;
    case BOOT_MEMBERS:    hub_boot_members(hub, conn); break;
    case BOOT_PINS:       hub_boot_pins(hub, conn); break;
    case BOOT_READ_CURSORS: hub_boot_read_cursors(hub, conn); break;
    case BOOT_BOOKMARKS:  hub_boot_bookmarks(hub, conn); break;
    case BOOT_EMOTES:     hub_boot_emotes(hub, conn); break;
    case BOOT_USER_GROUPS: hub_boot_user_groups(hub, conn); break;
    case BOOT_HUDDLES:    hub_boot_huddles(hub, conn); break;
    case BOOT_DONE:       break;
    }
}

// ===========================================================================
// Channel management
// ===========================================================================

bool hub_take_token(Hub *hub, HubConn *conn, uint64_t channel_id) {
    HubUser *user = &hub->users[conn->user_index];
    if (rate_bucket_take(&user->bucket, &hub->config.live.user_rate, link_now_ms())) {
        return true;
    }
    hub_send_error(conn, PROTO_ERR_RATE_LIMITED, channel_id);
    return false;
}

bool hub_quota_allows(const Hub *hub, int32_t user_index, uint64_t add_bytes) {
    if (hub == NULL || user_index < 0 || (uint32_t)user_index >= hub->user_count) {
        return false;
    }
    const HubUser *user = &hub->users[user_index];
    uint64_t quota = hub_user_quota(hub, user_index);  // Part 21: per-user override.
    if (user->stored_bytes > quota || user->pending_upload_bytes > quota - user->stored_bytes) {
        return false;
    }
    uint64_t used = user->stored_bytes + user->pending_upload_bytes;
    return add_bytes <= quota - used;
}

// Adds a membership in the database and in memory.
static ErrCode hub_add_member(Hub *hub, int32_t channel_index, int32_t user_index) {
    ErrCode err = sdb_insert_member(hub->db, hub->channels[channel_index].id,
                                    hub->users[user_index].id, hub_wall_clock_ms());
    if (err == ERR_OK) {
        hub_set_membership(hub, channel_index, user_index, true);
    }
    return err;
}

static ErrCode hub_handle_create_channel(Hub *hub, HubConn *conn, const Packet *p) {
    StrSlice name = p->data.create_channel.name;
    if (hub_user_is_guest(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);  // Part 16: guests never create.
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
        return err;  // Storage failure: drop the connection, keep serving others.
    }
    Packet channel = hub_channel_packet(hub, &hub->channels[index]);
    hub_send_to_user(hub, conn->user_index, &channel);
    Packet member = hub_member_packet(hub, index, conn->user_index);
    hub_send_to_user(hub, conn->user_index, &member);
    return ERR_OK;
}

static ErrCode hub_handle_invite(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.invite.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    // "No such channel" and "not a member" get the same answer, so outsiders
    // cannot probe which channel ids exist.
    // A DM stays between its two users: inviting into one is refused alike.
    // Part 16: group DMs keep their member set and guests never invite.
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
        return ERR_OK;  // Idempotent.
    }
    if (hub_barrier_blocks_channel(hub, ch, target)) {
        hub_send_error(conn, PROTO_ERR_INFO_BARRIER, channel_id);  // Part 21.
        return ERR_OK;
    }
    // A single-channel guest stays in its one channel; a multi-channel guest
    // may be added, but only by the channel's creator.
    ProtoGuestKind guest = hub->users[target].guest_kind;
    bool is_creator = hub->channels[ch].creator_id == hub->users[conn->user_index].id;
    if (guest == PROTO_GUEST_SINGLE || (guest == PROTO_GUEST_MULTI && !is_creator)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    return hub_join_member(hub, ch, target);
}

// Direct messages: any user may open one with any other user (or with
// themselves, for notes). The first OPEN_DM creates it and introduces it to
// both users; later ones only re-announce it to the asker, which is what
// lets their client switch to it.
static ErrCode hub_handle_open_dm(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t target = hub_find_user_by_id(hub, p->data.open_dm.user_id);
    // Part 16: a guest may only DM people it can see (and nobody can tell
    // a hidden user from a missing one).
    if (target < 0 || !hub_user_can_see(hub, conn->user_index, target)) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_USER, 0);
        return ERR_OK;
    }
    if (target != conn->user_index && hub_barrier_blocks(hub, conn->user_index, target)) {
        hub_send_error(conn, PROTO_ERR_INFO_BARRIER, 0);  // Part 21.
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
        return err;  // Storage failure: drop the connection, keep serving others.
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

// ===========================================================================
// Messages and backfill
// ===========================================================================

static ErrCode hub_handle_publish_identity(Hub *hub, HubConn *conn, const Packet *p) {
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    E2eePublicBundle bundle = {0};
    memcpy(bundle.ed25519_pk, p->data.publish_identity.ed25519_pk, E2EE_ED25519_PK_BYTES);
    memcpy(bundle.x25519_pk, p->data.publish_identity.x25519_pk, E2EE_X25519_PK_BYTES);
    memcpy(bundle.signature, p->data.publish_identity.signature, E2EE_SIG_BYTES);
    if (!e2ee_bundle_verify(&bundle)) {
        return ERR_MALFORMED_PACKET;
    }
    HubUser *user = &hub->users[conn->user_index];
    if (user->has_e2ee_key &&
        memcmp(&user->e2ee_key, &bundle, sizeof(bundle)) == 0) {
        return ERR_OK;  // Idempotent republish on reconnect.
    }
    ErrCode err = sdb_set_user_e2ee_key(hub->db, user->id, &bundle);
    if (err != ERR_OK) {
        return err;
    }
    user->has_e2ee_key = true;
    user->e2ee_key = bundle;
    Packet announced = hub_identity_packet(user);
    hub_broadcast_about(hub, conn->user_index, &announced);
    hub_fed_on_key_rotate(hub, conn->user_index);
    return ERR_OK;
}

static ErrCode hub_validate_e2ee_action(Hub *hub, HubConn *conn, const Packet *p, uint64_t author_id,
                                        bool *out_allowed) {
    *out_allowed = false;
    uint64_t channel_id = p->data.send_e2ee.channel_id;
    switch (p->data.send_e2ee.msg_kind) {
    case PROTO_MSG_POST:
        if (p->data.send_e2ee.parent_id != 0) {
            bool found = false;
            SdbMessageMeta parent = {0};
            ErrCode err = sdb_get_message_meta(hub->db, p->data.send_e2ee.parent_id, &found, &parent);
            if (err != ERR_OK) {
                return err;
            }
            // Single-level threads: parent must exist in this channel, be a root POST, and not deleted.
            if (!found || parent.channel_id != channel_id || parent.msg_kind != PROTO_MSG_POST ||
                parent.parent_id != 0 || parent.deleted) {
                hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
                return ERR_OK;
            }
        }
        *out_allowed = true;
        return ERR_OK;
    case PROTO_MSG_EDIT:
    case PROTO_MSG_DELETE: {
        bool found = false;
        SdbMessageMeta target = {0};
        ErrCode err = sdb_get_message_meta(hub->db, p->data.send_e2ee.target_message_id, &found, &target);
        if (err != ERR_OK) {
            return err;
        }
        // Strictly author-only: only the original message author may edit or delete it.
        bool is_edit = (p->data.send_e2ee.msg_kind == PROTO_MSG_EDIT);
        if (!found || target.channel_id != channel_id || target.msg_kind != PROTO_MSG_POST ||
            target.author_id != author_id || (is_edit && target.deleted)) {
            hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
            return ERR_OK;
        }
        *out_allowed = true;
        return ERR_OK;
    }
    }
    hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
    return ERR_OK;
}

static ErrCode hub_handle_send_e2ee(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.send_e2ee.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    bool is_post = p->data.send_e2ee.msg_kind == PROTO_MSG_POST;
    if (hub_refuse_if_archived(hub, conn, ch) ||
        (is_post && hub_refuse_if_cannot_post(hub, conn, ch, p->data.send_e2ee.parent_id != 0)) ||
        !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    uint64_t author_id = hub->users[conn->user_index].id;
    bool allowed = false;
    ErrCode err = hub_validate_e2ee_action(hub, conn, p, author_id, &allowed);
    if (err != ERR_OK || !allowed) {
        return err;
    }
    if (p->data.send_e2ee.has_blob) {
        bool is_owned = false;
        uint64_t size = 0;
        err = sdb_blob_owned(hub->db, p->data.send_e2ee.blob_sha256, author_id, &is_owned, &size);
        if (err != ERR_OK) {
            return err;
        }
        if (!is_owned || size != p->data.send_e2ee.blob_size) {
            hub_send_error(conn, PROTO_ERR_NO_SUCH_BLOB, channel_id);
            return ERR_OK;
        }
        for (uint8_t i = 0; i < p->data.send_e2ee.extra_blob_count; i++) {
            is_owned = false;
            size = 0;
            err = sdb_blob_owned(hub->db, p->data.send_e2ee.extra_blob_sha256[i], author_id,
                                 &is_owned, &size);
            if (err != ERR_OK) {
                return err;
            }
            if (!is_owned || size != p->data.send_e2ee.extra_blob_size[i]) {
                hub_send_error(conn, PROTO_ERR_NO_SUCH_BLOB, channel_id);
                return ERR_OK;
            }
        }
    }

    uint64_t next_id = hub->next_message_id + 1u;
    int64_t sent_at = hub_wall_clock_ms();
    Packet msg = {0};
    msg.type = PACKET_E2EE_MESSAGE;
    msg.data.e2ee_message.message_id = next_id;
    msg.data.e2ee_message.channel_id = channel_id;
    msg.data.e2ee_message.author_id = author_id;
    msg.data.e2ee_message.sent_at_ms = sent_at;
    msg.data.e2ee_message.msg_kind = p->data.send_e2ee.msg_kind;
    msg.data.e2ee_message.parent_id = p->data.send_e2ee.parent_id;
    msg.data.e2ee_message.target_message_id = p->data.send_e2ee.target_message_id;
    msg.data.e2ee_message.broadcast_to_channel = p->data.send_e2ee.broadcast_to_channel;
    msg.data.e2ee_message.has_blob = p->data.send_e2ee.has_blob;
    if (p->data.send_e2ee.has_blob) {
        memcpy(msg.data.e2ee_message.blob_sha256, p->data.send_e2ee.blob_sha256,
               PROTO_SHA256_BYTES);
        msg.data.e2ee_message.blob_size = p->data.send_e2ee.blob_size;
        msg.data.e2ee_message.extra_blob_count = p->data.send_e2ee.extra_blob_count;
        for (uint8_t i = 0; i < p->data.send_e2ee.extra_blob_count; i++) {
            memcpy(msg.data.e2ee_message.extra_blob_sha256[i],
                   p->data.send_e2ee.extra_blob_sha256[i], PROTO_SHA256_BYTES);
            msg.data.e2ee_message.extra_blob_size[i] = p->data.send_e2ee.extra_blob_size[i];
        }
    }
    msg.data.e2ee_message.ciphertext = p->data.send_e2ee.ciphertext;

    size_t encoded_len = 0;
    err = proto_packet_encode(&msg, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t rec_bytes = (uint64_t)seglog_record_size(encoded_len);
    if (!hub_quota_allows(hub, conn->user_index, rec_bytes)) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, channel_id);
        return ERR_OK;
    }
    ByteSlice payload = bytes_make(hub->fanout_buf, encoded_len);
    err = seglog_append(hub->seglog, channel_id, next_id, author_id, sent_at,
                        (uint8_t)PACKET_E2EE_MESSAGE, (uint8_t)PROTO_FLAG_E2EE, payload);
    if (err != ERR_OK) {
        return err;
    }
    SdbMessageMeta meta = {
        .message_id = next_id,
        .channel_id = channel_id,
        .author_id = author_id,
        .msg_kind = (uint8_t)p->data.send_e2ee.msg_kind,
        .parent_id = p->data.send_e2ee.parent_id,
        .target_message_id = p->data.send_e2ee.target_message_id,
        .broadcast_to_channel = p->data.send_e2ee.broadcast_to_channel,
    };
    err = sdb_record_message_meta(hub->db, &meta);
    if (err == ERR_OK && p->data.send_e2ee.msg_kind == PROTO_MSG_POST &&
        p->data.send_e2ee.parent_id != 0) {
        err = sdb_bump_thread_reply(hub->db, p->data.send_e2ee.parent_id, sent_at);
    } else if (err == ERR_OK && p->data.send_e2ee.msg_kind == PROTO_MSG_EDIT) {
        err = sdb_mark_message_edited(hub->db, p->data.send_e2ee.target_message_id, sent_at);
    } else if (err == ERR_OK && p->data.send_e2ee.msg_kind == PROTO_MSG_DELETE) {
        err = sdb_mark_message_deleted(hub->db, p->data.send_e2ee.target_message_id);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub->next_message_id = next_id;
    hub->users[conn->user_index].stored_bytes += rec_bytes;
    if (p->data.send_e2ee.has_blob) {
        err = sdb_record_channel_blob(hub->db, channel_id, p->data.send_e2ee.blob_sha256);
        if (err != ERR_OK) {
            return err;
        }
        for (uint8_t i = 0; i < p->data.send_e2ee.extra_blob_count; i++) {
            err = sdb_record_channel_blob(hub->db, channel_id,
                                          p->data.send_e2ee.extra_blob_sha256[i]);
            if (err != ERR_OK) {
                return err;
            }
        }
    }
    if (p->data.send_e2ee.client_nonce != 0u) {
        Packet ack = {0};
        ack.type = PACKET_MESSAGE_ACK;
        ack.data.message_ack.channel_id = channel_id;
        ack.data.message_ack.client_nonce = p->data.send_e2ee.client_nonce;
        ack.data.message_ack.message_id = next_id;
        ack.data.message_ack.sent_at_ms = sent_at;
        hub_send(conn, &ack);
    }
    ProtoFrameHeader hdr = {
        .opcode = (uint8_t)PACKET_E2EE_MESSAGE,
        .flags = (uint8_t)PROTO_FLAG_E2EE,
        .channel_id = channel_id,
        .message_id = next_id,
    };
    hub_fan_out_raw(hub, ch, &hdr, payload);
    // Part 20: forward posts, threads, edits, deletes, and attachments in shared channels.
    if (hub->channels[ch].is_shared) {
        if (p->data.send_e2ee.msg_kind == PROTO_MSG_POST) {
            if (p->data.send_e2ee.parent_id != 0) {
                hub_fed_on_thread_reply(hub, ch, conn->user_index, next_id, p->data.send_e2ee.parent_id,
                                        p->data.send_e2ee.ciphertext);
            } else if (p->data.send_e2ee.has_blob) {
                hub_fed_on_attachment(hub, ch, conn->user_index, next_id, p->data.send_e2ee.blob_sha256,
                                      p->data.send_e2ee.blob_size, p->data.send_e2ee.ciphertext);
            } else {
                hub_fed_on_message(hub, ch, conn->user_index, next_id, p->data.send_e2ee.ciphertext);
            }
        } else if (p->data.send_e2ee.msg_kind == PROTO_MSG_EDIT) {
            hub_fed_on_edit(hub, ch, conn->user_index, p->data.send_e2ee.target_message_id, p->data.send_e2ee.ciphertext);
        } else if (p->data.send_e2ee.msg_kind == PROTO_MSG_DELETE) {
            hub_fed_on_delete(hub, ch, conn->user_index, p->data.send_e2ee.target_message_id);
        }
    }
    return ERR_OK;
}

static ErrCode hub_handle_send_text(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.send_text.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || hub_refuse_if_cannot_post(hub, conn, ch, false) ||
        !hub_take_token(hub, conn, channel_id)) {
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
    uint8_t frame_flags = link_last_rx_flags(conn->link);
    return hub_persist_and_fan_out_message(hub, conn, ch, &msg, frame_flags,
                                           p->data.send_text.client_nonce);
}

static uint64_t hub_monotonic_us(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void hub_fan_out_raw(Hub *hub, int32_t channel_index, const ProtoFrameHeader *hdr,
                     ByteSlice encoded_payload) {
    uint64_t start_us = hub_monotonic_us();
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *other = hub->conns[i];
        if (hub_conn_is_authed(other) && hub_is_member(hub, other->user_index, channel_index) &&
            hub_bit_get(other->synced_bits, (uint32_t)channel_index)) {
            hub_send_raw(other, hdr, encoded_payload);
        }
    }
    // Part 13: /metrics fan-out latency histogram (encrypt + queue for all).
    hub_metrics_observe_fanout(&hub->metrics, hub_monotonic_us() - start_us);
}

void hub_fan_out_message(Hub *hub, int32_t channel_index, const Packet *message) {
    size_t encoded_len = 0;
    if (proto_packet_encode(message, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len) !=
        ERR_OK) {
        return;
    }
    ProtoFrameHeader hdr = proto_packet_frame_header(message, encoded_len + CRYPTO_STREAM_ABYTES,
                                                     PROTO_FLAG_NONE);
    hub_fan_out_raw(hub, channel_index, &hdr, bytes_make(hub->fanout_buf, encoded_len));
}

ErrCode hub_persist_and_fan_out_message(Hub *hub, HubConn *sender, int32_t channel_index,
                                        Packet *msg, uint8_t frame_flags, uint64_t client_nonce) {
    uint64_t next_id = hub->next_message_id + 1u;
    msg->data.message.message_id = next_id;
    size_t encoded_len = 0;
    ErrCode err = proto_packet_encode(msg, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t rec_bytes = (uint64_t)seglog_record_size(encoded_len);
    if (!hub_quota_allows(hub, sender->user_index, rec_bytes)) {
        hub_send_error(sender, PROTO_ERR_LIMIT_REACHED, msg->data.message.channel_id);
        return ERR_OK;
    }
    ByteSlice payload = bytes_make(hub->fanout_buf, encoded_len);
    err = seglog_append(hub->seglog, msg->data.message.channel_id, next_id,
                        msg->data.message.author_id, msg->data.message.sent_at_ms,
                        (uint8_t)PACKET_MESSAGE, frame_flags, payload);
    if (err != ERR_OK) {
        return err;
    }
    hub->next_message_id = next_id;
    hub->users[sender->user_index].stored_bytes += rec_bytes;
    if (client_nonce != 0u) {
        Packet ack = {0};
        ack.type = PACKET_MESSAGE_ACK;
        ack.data.message_ack.channel_id = msg->data.message.channel_id;
        ack.data.message_ack.client_nonce = client_nonce;
        ack.data.message_ack.message_id = next_id;
        ack.data.message_ack.sent_at_ms = msg->data.message.sent_at_ms;
        hub_send(sender, &ack);
    }
    ProtoFrameHeader hdr = {
        .opcode = (uint8_t)PACKET_MESSAGE,
        .flags = frame_flags,
        .channel_id = msg->data.message.channel_id,
        .message_id = next_id,
    };
    hub_fan_out_raw(hub, channel_index, &hdr, payload);
    return ERR_OK;
}

typedef struct {
    Hub *hub;
    HubConn *conn;
    size_t budget_bytes;
    size_t used_bytes;
    uint32_t max_messages;
    uint32_t sent;
    uint64_t last_id;
    bool has_more;
} SyncPage;

static bool hub_sync_seg_visit(const SegRecordView *rec, void *userdata) {
    SyncPage *page = userdata;
    // Part 12: never serve ciphertext for deleted messages (or edits to them).
    // Part 21: nor plaintext messages a moderator removed.
    if (rec->opcode == (uint8_t)PACKET_E2EE_MESSAGE || rec->opcode == (uint8_t)PACKET_MESSAGE) {
        bool redacted = false;
        if (sdb_record_is_redacted(page->hub->db, rec->message_id, &redacted) == ERR_OK &&
            redacted) {
            page->last_id = rec->message_id;
            return true;
        }
    }
    size_t wire = PROTO_FRAME_HEADER_BYTES + rec->payload.len + CRYPTO_STREAM_ABYTES;
    uint32_t cap = (page->max_messages > 0) ? page->max_messages : HUB_SYNC_PAGE_MESSAGES;
    if (page->sent >= cap || page->used_bytes + wire > page->budget_bytes) {
        page->has_more = true;
        return false;
    }
    ProtoFrameHeader hdr = {
        .opcode = rec->opcode,
        .flags = rec->frame_flags,
        .channel_id = rec->channel_id,
        .message_id = rec->message_id,
    };
    // Zero-copy scrollback: encrypt straight out of the mmap'd segment into TX.
    hub_send_raw(page->conn, &hdr, rec->payload);
    page->used_bytes += wire;
    page->sent++;
    page->last_id = rec->message_id;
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

static ErrCode hub_handle_backfill_all(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t cursor_ch = p->data.backfill_all.cursor_channel_id;
    uint64_t cursor_after = p->data.backfill_all.cursor_after_id;
    uint32_t limit = p->data.backfill_all.max_messages;
    if (limit == 0 || limit > PROTO_BACKFILL_MAX_MESSAGES) {
        limit = PROTO_BACKFILL_MAX_MESSAGES;
    }

    uint32_t total_channels = 0;
    uint32_t channels_done = 0;
    uint64_t next_ch = 0;
    uint64_t next_after = 0;
    bool has_more = false;
    size_t budget = hub_sync_budget(conn);
    size_t used = 0;
    uint32_t sent_total = 0;

    for (uint32_t i = 0; i < hub->channel_count; i++) {
        if (!hub_is_member(hub, conn->user_index, (int32_t)i)) {
            continue;
        }
        total_channels++;
        uint64_t ch_id = hub->channels[i].id;
        if (cursor_ch != 0 && ch_id < cursor_ch) {
            channels_done++;
            continue;
        }
        if (has_more) {
            continue;
        }
        uint64_t after_id = (ch_id == cursor_ch) ? cursor_after : 0u;
        uint32_t rem = (limit > sent_total) ? (limit - sent_total) : 0u;
        if (rem == 0 || used >= budget) {
            has_more = true;
            next_ch = ch_id;
            next_after = after_id;
            continue;
        }
        SyncPage page = {
            .hub = hub,
            .conn = conn,
            .budget_bytes = budget - used,
            .max_messages = rem,
            .last_id = after_id,
        };
        ErrCode err = seglog_visit_after(hub->seglog, ch_id, after_id, rem + 1u,
                                         hub_sync_seg_visit, &page);
        if (err != ERR_OK) {
            return err;
        }
        used += page.used_bytes;
        sent_total += page.sent;
        if (page.has_more) {
            has_more = true;
            next_ch = ch_id;
            next_after = page.last_id;
        } else {
            channels_done++;
        }
    }

    Packet done = {0};
    done.type = PACKET_BACKFILL_DONE;
    done.data.backfill_done.next_channel_id = has_more ? next_ch : 0u;
    done.data.backfill_done.next_after_id = has_more ? next_after : 0u;
    done.data.backfill_done.has_more = has_more;
    done.data.backfill_done.channels_done = channels_done;
    done.data.backfill_done.total_channels = total_channels;
    hub_send(conn, &done);
    return ERR_OK;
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
    SyncPage page = {.hub = hub, .conn = conn, .budget_bytes = hub_sync_budget(conn),
                     .last_id = p->data.sync.after_id};
    // One extra record tells us whether more remain after a full page.
    ErrCode err = seglog_visit_after(hub->seglog, channel_id, p->data.sync.after_id,
                                     HUB_SYNC_PAGE_MESSAGES + 1u, hub_sync_seg_visit, &page);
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
    // Part 16: a federation link carries FED envelopes only, and only a
    // connection that never signed in may become one (hub_fed.c checks).
    if (packet->type == PACKET_FED || conn->is_fed) {
        return (packet->type == PACKET_FED) ? hub_fed_on_packet(hub, conn, packet) : ERR_MALFORMED_PACKET;
    }
    if (conn->is_totp_pending) {
        // Password accepted, 2FA code outstanding: nothing else is allowed.
        return (packet->type == PACKET_TOTP_VERIFY) ? hub_handle_totp_verify(hub, conn, packet)
                                                    : ERR_MALFORMED_PACKET;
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
    case PACKET_PUBLISH_IDENTITY: return hub_handle_publish_identity(hub, conn, packet);
    case PACKET_SEND_E2EE:        return hub_handle_send_e2ee(hub, conn, packet);
    case PACKET_LEAVE_CHANNEL:    return hub_handle_leave_channel(hub, conn, packet);
    case PACKET_KICK:             return hub_handle_kick(hub, conn, packet);
    case PACKET_SEND_SENDER_KEY:  return hub_handle_send_sender_key(hub, conn, packet);
    case PACKET_INVITE_LINK_CREATE: return hub_handle_invite_link_create(hub, conn, packet);
    case PACKET_INVITE_LINK_REVOKE: return hub_handle_invite_link_revoke(hub, conn, packet);
    case PACKET_INVITE_LINK_LIST:   return hub_handle_invite_link_list(hub, conn);
    case PACKET_PIN_SET:            return hub_handle_pin_set(hub, conn, packet);
    case PACKET_TYPING:             return hub_handle_typing(hub, conn, packet);
    case PACKET_READ_CURSOR:        return hub_handle_read_cursor(hub, conn, packet);
    case PACKET_SCHEDULED_CREATE:   return hub_handle_scheduled_create(hub, conn, packet);
    case PACKET_SCHEDULED_CANCEL:   return hub_handle_scheduled_cancel(hub, conn, packet);
    case PACKET_SCHEDULED_LIST:     return hub_handle_scheduled_list(hub, conn);
    case PACKET_BOOKMARK_SYNC:      return hub_handle_bookmark_sync(hub, conn, packet);
    case PACKET_SET_PRESENCE:       return hub_handle_set_presence(hub, conn, packet);
    case PACKET_USER_GROUP_SET:     return hub_handle_user_group_set(hub, conn, packet);
    case PACKET_CHANGE_PASSWORD:    return hub_handle_change_password(hub, conn, packet);
    case PACKET_DELETE_ACCOUNT:     return hub_handle_delete_account(hub, conn, packet);
    case PACKET_TOTP:               return hub_handle_totp(hub, conn, packet);
    case PACKET_KEY_BACKUP:         return hub_handle_key_backup(hub, conn, packet);
    case PACKET_DEVICE_LINK:        return hub_handle_device_link(hub, conn, packet);
    case PACKET_CHANNEL_LIST_PUBLIC: return hub_handle_channel_list_public(hub, conn);
    case PACKET_CHANNEL_JOIN:       return hub_handle_channel_join(hub, conn, packet);
    case PACKET_CHANNEL_UPDATE:     return hub_handle_channel_update(hub, conn, packet);
    case PACKET_OPEN_GROUP_DM:      return hub_handle_open_group_dm(hub, conn, packet);
    case PACKET_CONVERT_GROUP_DM:   return hub_handle_convert_group_dm(hub, conn, packet);
    case PACKET_GUEST_INVITE_CREATE: return hub_handle_guest_invite_create(hub, conn, packet);
    case PACKET_DOC_SYNC:           return hub_handle_doc_sync(hub, conn, packet);
    case PACKET_SIDEBAR_SYNC:       return hub_handle_sidebar_sync(hub, conn, packet);
    case PACKET_DOC_OP:             return hub_handle_doc_op(hub, conn, packet);
    case PACKET_BACKFILL_ALL:       return hub_handle_backfill_all(hub, conn, packet);
    case PACKET_HUDDLE_START:       return hub_handle_huddle_start(hub, conn, packet);
    case PACKET_HUDDLE_JOIN:        return hub_handle_huddle_join(hub, conn, packet);
    case PACKET_HUDDLE_LEAVE:       return hub_handle_huddle_leave(hub, conn, packet);
    case PACKET_HUDDLE_STATE:       return hub_handle_huddle_state(hub, conn, packet);
    case PACKET_HUDDLE_KEY:         return hub_handle_huddle_key(hub, conn, packet);
    case PACKET_ADMIN:              return hub_handle_admin(hub, conn, packet);
    case PACKET_REPORT_MESSAGE:     return hub_handle_report_message(hub, conn, packet);
    case PACKET_FED:                // Handled above.
    case PACKET_TOTP_VERIFY:
        break;  // Only valid while a sign-in waits for its 2FA code (above).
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
    case PACKET_IDENTITY_KEY:
    case PACKET_E2EE_MESSAGE:
    case PACKET_MEMBER_LEFT:
    case PACKET_SENDER_KEY:
    case PACKET_WORKSPACE_INFO:
    case PACKET_INVITE_LINK:
    case PACKET_INVITE_LINK_LIST_DONE:
    case PACKET_PIN_UPDATE:
    case PACKET_SCHEDULED_ITEM:
    case PACKET_SCHEDULED_LIST_DONE:
    case PACKET_USER_GROUP:
    case PACKET_CHANNEL_DIRECTORY:
    case PACKET_CHANNEL_LIST_DONE:
    case PACKET_CHANNEL_REMOVED:
    case PACKET_DOC_SYNC_DONE:
    case PACKET_BACKFILL_DONE:
    case PACKET_HUDDLE_PARTICIPANTS:
    case PACKET_ADMIN_RESULT:
    case PACKET_ADMIN_USER:
    case PACKET_ADMIN_AUDIT:
    case PACKET_ADMIN_REPORT:
    case PACKET_ADMIN_STATS:
    case PACKET_ADMIN_LIST_DONE:
    case PACKET_MODERATION:
        break;  // Unreachable: the decoder rejects server->client types.
    }
    return ERR_MALFORMED_PACKET;
}
