// Part 16 (protocol v15): public/private channels, the channel browser,
// topics and descriptions, rename / archive / delete, and group DMs.
//
// Security model:
//   * Every change is authorized here. Creator only: rename, visibility,
//     archive, unarchive, delete (#general has creator 0: nobody). Part 21:
//     the channel's managers may do the same except delete; workspace admins
//     and owners may do all of it in any channel. Topic and
//     description: any member who is not a guest. DMs and group DMs are
//     never updated (a group DM is converted instead).
//   * Guests never browse, join, create or update channels.
//   * "No such channel", "private" and "not a member" get the same answer,
//     so outsiders cannot probe which channel ids exist.
//   * An archived channel is read-only (hub_refuse_if_archived is checked by
//     every handler that would add to it).
//   * A deleted channel keeps its slot (ids stay sorted) but has no members,
//     no name and is never announced again.

#include <stdio.h>
#include <string.h>

#include "core/attachment.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

// ===========================================================================
// Packets and introductions
// ===========================================================================

Packet hub_channel_packet(const Hub *hub, const HubChannel *channel) {
    (void)hub;
    Packet p = {0};
    p.type = PACKET_CHANNEL;
    p.data.channel.channel_id = channel->id;
    p.data.channel.visibility = PROTO_VISIBILITY_PRIVATE;
    p.data.channel.docs_rev = channel->docs_rev;
    p.data.channel.member_epoch = channel->member_epoch;
    if (channel->is_dm) {
        p.data.channel.kind = PROTO_CHANNEL_DM;
        p.data.channel.dm_user_ids[0] = channel->dm_user_ids[0];
        p.data.channel.dm_user_ids[1] = channel->dm_user_ids[1];
        return p;
    }
    if (channel->is_group_dm) {
        p.data.channel.kind = PROTO_CHANNEL_GROUP_DM;
        return p;
    }
    p.data.channel.kind = PROTO_CHANNEL_NAMED;
    p.data.channel.name = str_make(channel->name, channel->name_len);
    p.data.channel.visibility = channel->visibility;
    p.data.channel.flags = channel->is_archived ? (uint8_t)PROTO_CHANNEL_ARCHIVED : 0u;
    if (channel->is_shared) {
        p.data.channel.flags |= (uint8_t)PROTO_CHANNEL_SHARED;  // Members bind crypto_id.
        p.data.channel.crypto_id = channel->crypto_id;
    }
    p.data.channel.creator_id = channel->creator_id;
    p.data.channel.topic = str_make(channel->topic, channel->topic_len);
    p.data.channel.description = str_make(channel->description, channel->description_len);
    p.data.channel.posting_policy = channel->posting_policy;  // Part 21 (v19).
    p.data.channel.manager_count = channel->manager_count;
    memcpy(p.data.channel.manager_ids, channel->manager_ids, sizeof(channel->manager_ids));
    return p;
}

void hub_announce_channel(Hub *hub, int32_t channel_index) {
    Packet p = hub_channel_packet(hub, &hub->channels[channel_index]);
    hub_send_to_members(hub, channel_index, &p);
}

void hub_introduce_channel(Hub *hub, int32_t channel_index, int32_t user_index) {
    Packet channel = hub_channel_packet(hub, &hub->channels[channel_index]);
    hub_send_to_user(hub, user_index, &channel);
    for (uint32_t u = 0; u < hub->user_count; u++) {
        if (hub_is_member(hub, (int32_t)u, channel_index)) {
            Packet member = hub_member_packet(hub, channel_index, (int32_t)u);
            hub_send_to_user(hub, user_index, &member);
        }
    }
}

ErrCode hub_join_member(Hub *hub, int32_t channel_index, int32_t user_index) {
    ErrCode err = sdb_insert_member(hub->db, hub->channels[channel_index].id, hub->users[user_index].id,
                                    hub_wall_clock_ms());
    if (err != ERR_OK) {
        return err;  // Storage failure: drop the connection, keep serving others.
    }
    hub_set_membership(hub, channel_index, user_index, true);
    // Guests learn who they can now see before any MEMBER names them.
    hub_guest_reveal_channel(hub, channel_index, user_index);
    hub_introduce_channel(hub, channel_index, user_index);
    Packet member = hub_member_packet(hub, channel_index, user_index);
    hub_send_to_members(hub, channel_index, &member);
    if (hub->channels[channel_index].is_shared && !hub->users[user_index].is_remote) {
        hub_fed_on_member(hub, channel_index, user_index, true);  // Part 16: the peer hub learns them.
    }
    return ERR_OK;
}

bool hub_refuse_if_archived(Hub *hub, HubConn *conn, int32_t channel_index) {
    if (channel_index < 0 || !hub->channels[channel_index].is_archived) {
        return false;
    }
    hub_send_error(conn, PROTO_ERR_ARCHIVED, hub->channels[channel_index].id);
    return true;
}

ErrCode hub_note_departure(Hub *hub, int32_t channel_index) {
    HubChannel *channel = &hub->channels[channel_index];
    ErrCode err = sdb_bump_member_epoch(hub->db, channel->id);
    if (err != ERR_OK) {
        return err;
    }
    channel->member_epoch++;
    hub_announce_channel(hub, channel_index);
    return ERR_OK;
}

static bool hub_channel_is_named(const HubChannel *channel) {
    return !channel->is_dm && !channel->is_group_dm && !channel->is_deleted;
}

// ===========================================================================
// Channel browser and self-join
// ===========================================================================

ErrCode hub_handle_channel_list_public(Hub *hub, HubConn *conn) {
    if (hub_user_is_guest(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    // A new request restarts the listing (the client wants a fresh view).
    conn->is_listing_directory = true;
    conn->list_i = 0;
    conn->list_count = 0;
    hub_pump_directory(hub, conn);
    return ERR_OK;
}

// Public channels, plus private ones the asker belongs to (Part 21: every
// named channel for an admin's console listing).
static bool hub_directory_lists(const Hub *hub, const HubConn *conn, int32_t channel_index) {
    const HubChannel *channel = &hub->channels[channel_index];
    if (!hub_channel_is_named(channel)) {
        return false;
    }
    return conn->is_admin_listing || channel->visibility == PROTO_VISIBILITY_PUBLIC ||
           hub_is_member(hub, conn->user_index, channel_index);
}

static Packet hub_directory_packet(const Hub *hub, const HubConn *conn, int32_t channel_index) {
    const HubChannel *channel = &hub->channels[channel_index];
    Packet p = {0};
    p.type = PACKET_CHANNEL_DIRECTORY;
    p.data.channel_directory.channel_id = channel->id;
    p.data.channel_directory.name = str_make(channel->name, channel->name_len);
    p.data.channel_directory.topic = str_make(channel->topic, channel->topic_len);
    p.data.channel_directory.description = str_make(channel->description, channel->description_len);
    p.data.channel_directory.flags = channel->is_archived ? (uint8_t)PROTO_CHANNEL_ARCHIVED : 0u;
    p.data.channel_directory.is_member = hub_is_member(hub, conn->user_index, channel_index);
    p.data.channel_directory.member_count = channel->member_count;
    p.data.channel_directory.creator_id = channel->creator_id;
    p.data.channel_directory.created_at_ms = channel->created_at_ms;
    return p;
}

void hub_pump_directory(Hub *hub, HubConn *conn) {
    if (!conn->is_listing_directory || conn->user_index < 0) {
        return;
    }
    while (conn->list_i < hub->channel_count && hub_boot_has_room(conn)) {
        int32_t ch = (int32_t)conn->list_i;
        if (hub_directory_lists(hub, conn, ch)) {
            Packet p = hub_directory_packet(hub, conn, ch);
            hub_send(conn, &p);
            conn->list_count++;
        }
        conn->list_i++;
    }
    if (conn->list_i >= hub->channel_count && hub_boot_has_room(conn)) {
        Packet done = {0};
        done.type = PACKET_CHANNEL_LIST_DONE;
        done.data.channel_list_done.count = conn->list_count;
        hub_send(conn, &done);
        conn->is_listing_directory = false;
        conn->is_admin_listing = false;
    }
}

ErrCode hub_handle_channel_join(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.channel_join.channel_id;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    bool is_open = ch >= 0 && hub_channel_is_named(&hub->channels[ch]) &&
                   hub->channels[ch].visibility == PROTO_VISIBILITY_PUBLIC;
    if (!is_open || hub_user_is_guest(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (hub_is_member(hub, conn->user_index, ch)) {
        hub_introduce_channel(hub, ch, conn->user_index);  // Idempotent: lets the client switch.
        return ERR_OK;
    }
    if (hub_barrier_blocks_channel(hub, ch, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_INFO_BARRIER, channel_id);  // Part 21.
        return ERR_OK;
    }
    if (hub_refuse_if_archived(hub, conn, ch) || !hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    LOG_INFO("user %llu joined channel %llu", (unsigned long long)hub->users[conn->user_index].id,
             (unsigned long long)channel_id);
    return hub_join_member(hub, ch, conn->user_index);
}

// ===========================================================================
// CHANNEL_UPDATE
// ===========================================================================

static bool hub_update_is_creator_only(ProtoChannelUpdateOp op) {
    switch (op) {
    case PROTO_CHUPD_TOPIC:
    case PROTO_CHUPD_DESCRIPTION:
        return false;
    case PROTO_CHUPD_RENAME:
    case PROTO_CHUPD_VISIBILITY:
    case PROTO_CHUPD_ARCHIVE:
    case PROTO_CHUPD_UNARCHIVE:
    case PROTO_CHUPD_DELETE:
        return true;
    }
    return true;
}

// The channel this update may change, or -1 (an error has been sent).
static int32_t hub_updatable_channel(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.channel_update.channel_id;
    ProtoChannelUpdateOp op = p->data.channel_update.op;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    if (ch < 0 || !hub_is_member(hub, conn->user_index, ch) || !hub_channel_is_named(&hub->channels[ch]) ||
        hub_user_is_guest(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return -1;
    }
    if (hub_update_is_creator_only(op) && !hub_may_manage_channel(hub, conn->user_index, ch, op == PROTO_CHUPD_DELETE)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return -1;
    }
    bool is_allowed_when_archived = op == PROTO_CHUPD_UNARCHIVE || op == PROTO_CHUPD_DELETE;
    if (!is_allowed_when_archived && hub_refuse_if_archived(hub, conn, ch)) {
        return -1;
    }
    return hub_take_token(hub, conn, channel_id) ? ch : -1;
}

static ErrCode hub_update_rename(Hub *hub, HubConn *conn, int32_t ch, StrSlice name) {
    HubChannel *channel = &hub->channels[ch];
    int32_t existing = hub_find_channel_by_name(hub, name);
    if (existing == ch) {
        return ERR_OK;  // Same name: nothing to do.
    }
    if (existing >= 0) {
        hub_send_error(conn, PROTO_ERR_CHANNEL_EXISTS, channel->id);
        return ERR_OK;
    }
    ErrCode err = sdb_set_channel_name(hub->db, channel->id, name);
    if (err != ERR_OK) {
        return err;
    }
    memcpy(channel->name, name.ptr, name.len);
    channel->name[name.len] = '\0';
    channel->name_len = name.len;
    return ERR_OK;
}

static ErrCode hub_update_text(Hub *hub, HubChannel *channel, ProtoChannelUpdateOp op, StrSlice text) {
    if (op == PROTO_CHUPD_TOPIC) {
        ErrCode err = sdb_set_channel_topic(hub->db, channel->id, text);
        if (err == ERR_OK) {
            memcpy(channel->topic, text.ptr, text.len);
            channel->topic[text.len] = '\0';
            channel->topic_len = text.len;
        }
        return err;
    }
    ErrCode err = sdb_set_channel_description(hub->db, channel->id, text);
    if (err == ERR_OK) {
        memcpy(channel->description, text.ptr, text.len);
        channel->description[text.len] = '\0';
        channel->description_len = text.len;
    }
    return err;
}

ErrCode hub_channel_set_archived(Hub *hub, int32_t channel_index, bool is_archived) {
    HubChannel *channel = &hub->channels[channel_index];
    if (channel->is_archived == is_archived) {
        return ERR_OK;
    }
    ErrCode err = sdb_set_channel_archived(hub->db, channel->id, is_archived ? hub_wall_clock_ms() : 0);
    if (err == ERR_OK) {
        channel->is_archived = is_archived;
    }
    return err;
}

// Members are told first (while they still are members), then everything
// in memory forgets the channel.
ErrCode hub_channel_delete(Hub *hub, int32_t ch, uint64_t by_user_id) {
    HubChannel *channel = &hub->channels[ch];
    ErrCode err = sdb_delete_channel(hub->db, channel->id, hub_wall_clock_ms());
    if (err != ERR_OK) {
        return err;
    }
    Packet removed = {0};
    removed.type = PACKET_CHANNEL_REMOVED;
    removed.data.channel_removed.channel_id = channel->id;
    removed.data.channel_removed.by_user_id = by_user_id;
    hub_send_to_members(hub, ch, &removed);
    for (uint32_t u = 0; u < hub->user_count; u++) {
        hub_set_membership(hub, ch, (int32_t)u, false);
    }
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        hub_bit_set(hub->conns[i]->synced_bits, (uint32_t)ch, false);
    }
    channel->is_deleted = true;
    channel->is_archived = false;
    channel->name_len = 0;
    channel->name[0] = '\0';
    channel->topic_len = 0;
    channel->description_len = 0;
    channel->doc_count = 0;
    channel->manager_count = 0;
    channel->posting_policy = PROTO_POST_EVERYONE;
    LOG_INFO("channel %llu deleted", (unsigned long long)channel->id);
    return ERR_OK;
}

static ErrCode hub_apply_update(Hub *hub, HubConn *conn, int32_t ch, const Packet *p) {
    HubChannel *channel = &hub->channels[ch];
    StrSlice text = p->data.channel_update.text;
    switch (p->data.channel_update.op) {
    case PROTO_CHUPD_RENAME:
        return hub_update_rename(hub, conn, ch, text);
    case PROTO_CHUPD_TOPIC:
    case PROTO_CHUPD_DESCRIPTION:
        return hub_update_text(hub, channel, p->data.channel_update.op, text);
    case PROTO_CHUPD_VISIBILITY: {
        ProtoVisibility visibility = p->data.channel_update.visibility;
        ErrCode err = sdb_set_channel_visibility(hub->db, channel->id, (uint8_t)visibility);
        if (err == ERR_OK) {
            channel->visibility = visibility;
        }
        return err;
    }
    case PROTO_CHUPD_ARCHIVE:
        return hub_channel_set_archived(hub, ch, true);
    case PROTO_CHUPD_UNARCHIVE:
        return hub_channel_set_archived(hub, ch, false);
    case PROTO_CHUPD_DELETE:
        return hub_channel_delete(hub, ch, hub->users[conn->user_index].id);
    }
    return ERR_MALFORMED_PACKET;
}

ErrCode hub_handle_channel_update(Hub *hub, HubConn *conn, const Packet *p) {
    int32_t ch = hub_updatable_channel(hub, conn, p);
    if (ch < 0) {
        return ERR_OK;
    }
    ErrCode err = hub_apply_update(hub, conn, ch, p);
    if (err == ERR_OK && !hub->channels[ch].is_deleted) {
        hub_announce_channel(hub, ch);  // Every member sees the new state (the asker included).
    }
    return err;
}

// ===========================================================================
// Group DMs
// ===========================================================================

// The full member set (asker included), ascending, or false when someone is
// unknown, deleted or hidden from the asker (all answered alike).
static bool hub_group_dm_members(const Hub *hub, int32_t self_index, ByteSlice others, uint64_t *out_ids,
                                 int32_t *out_indexes, size_t *out_count) {
    size_t count = proto_ids_count(others);
    uint64_t self_id = hub->users[self_index].id;
    size_t n = 0;
    bool is_self_placed = false;
    for (size_t i = 0; i < count; i++) {
        uint64_t id = proto_ids_at(others, i);
        int32_t index = hub_find_user_by_id(hub, id);
        // Part 16: remote (federated) people only take part in their shared channel.
        if (id == self_id || index < 0 || hub->users[index].is_deactivated || hub->users[index].is_remote ||
            !hub_user_can_see(hub, self_index, index)) {
            return false;
        }
        if (!is_self_placed && self_id < id) {
            out_ids[n] = self_id;
            out_indexes[n] = self_index;
            n++;
            is_self_placed = true;
        }
        out_ids[n] = id;
        out_indexes[n] = index;
        n++;
    }
    if (!is_self_placed) {
        out_ids[n] = self_id;
        out_indexes[n] = self_index;
        n++;
    }
    *out_count = n;
    return true;
}

// "@gdm-" + the first 16 bytes (hex) of SHA-256 over the member ids: a
// unique name column value no #channel can ever have ('@' is not allowed).
static void hub_group_dm_key(const uint64_t *ids, size_t count, char out[64]) {
    uint8_t wire[(PROTO_MAX_GROUP_DM_OTHERS + 1u) * 8u];
    proto_ids_write(ids, count, wire);
    uint8_t digest[CRYPTO_SHA256_BYTES];
    crypto_sha256(bytes_make(wire, count * 8u), digest);
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(digest, hex);
    snprintf(out, 64, "@gdm-%.32s", hex);
}

static ErrCode hub_create_group_dm(Hub *hub, HubConn *conn, const uint64_t *ids, const int32_t *indexes,
                                   size_t count) {
    char key[64];
    hub_group_dm_key(ids, count, key);
    uint64_t self_id = hub->users[conn->user_index].id;
    int64_t now_ms = hub_wall_clock_ms();
    uint64_t id = 0;
    int32_t ch = -1;
    ErrCode err = sdb_insert_group_dm(hub->db, str_from_cstr(key), self_id, now_ms, ids, count, &id);
    if (err == ERR_OK) {
        err = hub_append_group_dm_channel(hub, id, &ch);
    }
    if (err != ERR_OK) {
        return err;  // Storage failure: drop the connection, keep serving others.
    }
    hub->channels[ch].creator_id = self_id;
    hub->channels[ch].created_at_ms = now_ms;
    for (size_t i = 0; i < count; i++) {
        hub_set_membership(hub, ch, indexes[i], true);
    }
    for (size_t i = 0; i < count; i++) {
        hub_guest_reveal_channel(hub, ch, indexes[i]);
    }
    for (size_t i = 0; i < count; i++) {
        hub_introduce_channel(hub, ch, indexes[i]);
    }
    return ERR_OK;
}

ErrCode hub_handle_open_group_dm(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t ids[PROTO_MAX_GROUP_DM_OTHERS + 1u];
    int32_t indexes[PROTO_MAX_GROUP_DM_OTHERS + 1u];
    size_t count = 0;
    if (proto_ids_count(p->data.open_group_dm.member_ids) > PROTO_MAX_GROUP_DM_OTHERS ||
        !hub_group_dm_members(hub, conn->user_index, p->data.open_group_dm.member_ids, ids, indexes, &count)) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_USER, 0);
        return ERR_OK;
    }
    for (size_t i = 0; i < count; i++) {
        if (indexes[i] != conn->user_index && hub_barrier_blocks(hub, conn->user_index, indexes[i])) {
            hub_send_error(conn, PROTO_ERR_INFO_BARRIER, 0);  // Part 21.
            return ERR_OK;
        }
    }
    int32_t existing = hub_find_group_dm(hub, ids, count);
    if (existing >= 0) {
        Packet channel = hub_channel_packet(hub, &hub->channels[existing]);
        hub_send(conn, &channel);  // Lets the asker's client switch to it.
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    if (hub->channel_count >= HUB_MAX_CHANNELS) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, 0);
        return ERR_OK;
    }
    return hub_create_group_dm(hub, conn, ids, indexes, count);
}

// Any member may turn a group DM into a private #channel they then own.
// Its history, members and keys stay; from then on people can be invited.
ErrCode hub_handle_convert_group_dm(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t channel_id = p->data.convert_group_dm.channel_id;
    StrSlice name = p->data.convert_group_dm.name;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    bool is_group_dm = ch >= 0 && hub->channels[ch].is_group_dm && !hub->channels[ch].is_deleted;
    if (!is_group_dm || !hub_is_member(hub, conn->user_index, ch) || hub_user_is_guest(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, channel_id)) {
        return ERR_OK;
    }
    if (hub_find_channel_by_name(hub, name) >= 0) {
        hub_send_error(conn, PROTO_ERR_CHANNEL_EXISTS, channel_id);
        return ERR_OK;
    }
    uint64_t self_id = hub->users[conn->user_index].id;
    ErrCode err = sdb_convert_group_dm(hub->db, channel_id, name, self_id);
    if (err != ERR_OK) {
        return err;
    }
    HubChannel *channel = &hub->channels[ch];
    channel->is_group_dm = false;
    channel->visibility = PROTO_VISIBILITY_PRIVATE;
    channel->creator_id = self_id;
    memcpy(channel->name, name.ptr, name.len);
    channel->name[name.len] = '\0';
    channel->name_len = name.len;
    hub_announce_channel(hub, ch);
    LOG_INFO("group DM %llu converted to a channel", (unsigned long long)channel_id);
    return ERR_OK;
}
