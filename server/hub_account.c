// Part 15 (protocol v14): presence, user groups, device-link relaying and
// status expiry. Account security (passwords, deletion, 2FA, key backups)
// lives in hub_security.c.
//
// Presence is per connection and aggregated per user: DND wins (a person who
// asked not to be disturbed on one device is not available on another), then
// ONLINE, then AWAY (every device idle). OFFLINE means no chat connection.
//
// Device links are relayed between two connections of ONE account and never
// stored: the hub sees only public keys and AEAD ciphertext (see
// src/crypto/device_link.h for why a relaying hub cannot pair itself in).

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "hub_internal.h"

// ===========================================================================
// Presence
// ===========================================================================

static bool hub_conn_counts_for(const HubConn *conn, int32_t index, const HubConn *joining,
                                const HubConn *leaving) {
    if (conn == leaving) {
        return false;
    }
    return conn == joining || (conn->user_index == index && !conn->is_data && !conn->should_close);
}

static ProtoPresence hub_presence_aggregate(const Hub *hub, int32_t index, const HubConn *joining,
                                            const HubConn *leaving) {
    if (hub->users[index].online_count == 0 || hub->users[index].is_deactivated) {
        return PROTO_PRESENCE_OFFLINE;
    }
    bool has_dnd = false;
    bool has_online = false;
    bool has_away = false;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        const HubConn *conn = hub->conns[i];
        if (!hub_conn_counts_for(conn, index, joining, leaving)) {
            continue;
        }
        has_dnd = has_dnd || conn->presence == PROTO_PRESENCE_DND;
        has_online = has_online || conn->presence == PROTO_PRESENCE_ONLINE;
        has_away = has_away || conn->presence == PROTO_PRESENCE_AWAY;
    }
    if (has_dnd) {
        return PROTO_PRESENCE_DND;
    }
    if (has_away && !has_online) {
        return PROTO_PRESENCE_AWAY;
    }
    return PROTO_PRESENCE_ONLINE;  // Also while the last connections are closing.
}

void hub_refresh_presence(Hub *hub, int32_t index, const HubConn *joining, const HubConn *leaving) {
    if (index < 0 || (uint32_t)index >= hub->user_count) {
        return;
    }
    ProtoPresence next = hub_presence_aggregate(hub, index, joining, leaving);
    if (next != hub->users[index].presence) {
        hub->users[index].presence = next;
        hub_broadcast_user(hub, index);
    }
}

ErrCode hub_handle_set_presence(Hub *hub, HubConn *conn, const Packet *p) {
    if (conn->presence == p->data.set_presence.presence) {
        return ERR_OK;  // Re-sent after every reconnect: nothing to tell anyone.
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    conn->presence = p->data.set_presence.presence;
    hub_refresh_presence(hub, conn->user_index, NULL, NULL);
    return ERR_OK;
}

// ===========================================================================
// User groups
// ===========================================================================

bool hub_user_group_name_taken(const Hub *hub, StrSlice name) {
    for (uint32_t i = 0; i < hub->user_group_count; i++) {
        const HubUserGroup *g = &hub->user_groups[i];
        if (g->name_len == name.len && memcmp(g->name, name.ptr, name.len) == 0) {
            return true;
        }
    }
    return false;
}

static int32_t hub_find_user_group(const Hub *hub, uint64_t group_id) {
    for (uint32_t i = 0; i < hub->user_group_count; i++) {
        if (hub->user_groups[i].id == group_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

// `wire` must hold PROTO_MAX_GROUP_MEMBERS * 8 bytes; the packet points into it.
static Packet hub_user_group_packet(const HubUserGroup *g, bool is_deleted, uint8_t *wire) {
    Packet p = {0};
    p.type = PACKET_USER_GROUP;
    p.data.user_group.group_id = g->id;
    p.data.user_group.creator_id = g->creator_id;
    p.data.user_group.name = str_make(g->name, g->name_len);
    p.data.user_group.is_deleted = is_deleted;
    if (!is_deleted) {
        proto_ids_write(g->member_ids, g->member_count, wire);
        p.data.user_group.member_ids = bytes_make(wire, (size_t)g->member_count * 8u);
    }
    return p;
}

static void hub_broadcast_user_group(Hub *hub, const HubUserGroup *g, bool is_deleted) {
    uint8_t wire[PROTO_MAX_GROUP_MEMBERS * 8u];
    Packet p = hub_user_group_packet(g, is_deleted, wire);
    hub_broadcast_to_members_only(hub, &p);  // Part 16: guests never see groups.
}

void hub_boot_user_groups(Hub *hub, HubConn *conn) {
    if (hub_user_is_guest(hub, conn->user_index)) {
        conn->boot_i = hub->user_group_count;  // Part 16: guests never see groups.
    }
    while (conn->boot_i < hub->user_group_count && hub_boot_has_room(conn)) {
        uint8_t wire[PROTO_MAX_GROUP_MEMBERS * 8u];
        Packet p = hub_user_group_packet(&hub->user_groups[conn->boot_i], false, wire);
        hub_send(conn, &p);
        conn->boot_i++;
    }
    if (conn->boot_i >= hub->user_group_count) {
        conn->boot_phase = BOOT_HUDDLES;
        conn->boot_i = 0;
    }
}

// Only live accounts can be members; ids arrive strictly ascending.
static bool hub_check_group_members(const Hub *hub, ByteSlice ids, uint64_t *out, uint32_t *out_count) {
    size_t count = proto_ids_count(ids);
    for (size_t i = 0; i < count; i++) {
        uint64_t id = proto_ids_at(ids, i);
        int32_t index = hub_find_user_by_id(hub, id);
        if (index < 0 || hub->users[index].is_deactivated) {
            return false;
        }
        out[i] = id;
    }
    *out_count = (uint32_t)count;
    return true;
}

static void hub_copy_group_name(HubUserGroup *g, StrSlice name) {
    memcpy(g->name, name.ptr, name.len);
    g->name[name.len] = '\0';
    g->name_len = name.len;
}

// A name may belong to one user OR one group, never both (the group being
// renamed may keep its own name).
static bool hub_group_name_is_free(const Hub *hub, StrSlice name, int32_t self_index) {
    if (hub_find_user_by_name(hub, name) >= 0) {
        return false;
    }
    for (uint32_t i = 0; i < hub->user_group_count; i++) {
        const HubUserGroup *g = &hub->user_groups[i];
        if ((int32_t)i != self_index && g->name_len == name.len && memcmp(g->name, name.ptr, name.len) == 0) {
            return false;
        }
    }
    return true;
}

static ErrCode hub_group_delete(Hub *hub, int32_t gi) {
    HubUserGroup removed = hub->user_groups[gi];
    ErrCode err = sdb_delete_user_group(hub->db, removed.id);
    if (err != ERR_OK) {
        return err;
    }
    uint32_t tail = hub->user_group_count - (uint32_t)gi - 1u;
    memmove(&hub->user_groups[gi], &hub->user_groups[gi + 1], tail * sizeof(HubUserGroup));
    hub->user_group_count--;
    hub_broadcast_user_group(hub, &removed, true);
    return ERR_OK;
}

static ErrCode hub_group_create(Hub *hub, HubConn *conn, const Packet *p, const HubUserGroup *draft) {
    if (hub->user_group_count >= HUB_MAX_USER_GROUPS) {
        hub_send_error(conn, PROTO_ERR_LIMIT_REACHED, 0);
        return ERR_OK;
    }
    uint64_t id = 0;
    ErrCode err = sdb_insert_user_group(hub->db, p->data.user_group_set.name, draft->creator_id,
                                        hub_wall_clock_ms(), p->data.user_group_set.member_ids, &id);
    if (err == ERR_ALREADY_EXISTS) {
        hub_send_error(conn, PROTO_ERR_NAME_TAKEN, 0);
        return ERR_OK;
    }
    if (err != ERR_OK) {
        return err;
    }
    HubUserGroup *g = &hub->user_groups[hub->user_group_count++];  // Ids only grow: stays sorted.
    *g = *draft;
    g->id = id;
    hub_broadcast_user_group(hub, g, false);
    return ERR_OK;
}

static ErrCode hub_group_update(Hub *hub, const Packet *p, int32_t gi, const HubUserGroup *draft) {
    HubUserGroup *g = &hub->user_groups[gi];
    ErrCode err = sdb_update_user_group(hub->db, g->id, p->data.user_group_set.name, p->data.user_group_set.member_ids);
    if (err != ERR_OK) {
        return err;
    }
    uint64_t id = g->id;
    *g = *draft;
    g->id = id;
    hub_broadcast_user_group(hub, g, false);
    return ERR_OK;
}

ErrCode hub_handle_user_group_set(Hub *hub, HubConn *conn, const Packet *p) {
    if (hub_user_is_guest(hub, conn->user_index)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);  // Part 16.
        return ERR_OK;
    }
    if (!hub_take_token(hub, conn, 0)) {
        return ERR_OK;
    }
    uint64_t self_id = hub->users[conn->user_index].id;
    uint64_t group_id = p->data.user_group_set.group_id;
    int32_t gi = (group_id != 0) ? hub_find_user_group(hub, group_id) : -1;
    if (group_id != 0 && (gi < 0 || hub->user_groups[gi].creator_id != self_id)) {
        hub_send_error(conn, PROTO_ERR_FORBIDDEN, 0);  // Unknown, or someone else's: same reply.
        return ERR_OK;
    }
    if (p->data.user_group_set.is_delete) {
        return hub_group_delete(hub, gi);
    }
    if (!hub_group_name_is_free(hub, p->data.user_group_set.name, gi)) {
        hub_send_error(conn, PROTO_ERR_NAME_TAKEN, 0);
        return ERR_OK;
    }
    HubUserGroup draft = {0};
    draft.creator_id = self_id;
    hub_copy_group_name(&draft, p->data.user_group_set.name);
    if (!hub_check_group_members(hub, p->data.user_group_set.member_ids, draft.member_ids, &draft.member_count)) {
        hub_send_error(conn, PROTO_ERR_NO_SUCH_USER, 0);
        return ERR_OK;
    }
    return (gi < 0) ? hub_group_create(hub, conn, p, &draft) : hub_group_update(hub, p, gi, &draft);
}

typedef struct {
    Hub *hub;
    uint32_t skipped;
} HubGroupLoad;

static bool hub_group_row_is_valid(const SdbUserGroup *row) {
    size_t count = row->member_ids.len / 8u;
    if (row->id == 0 || row->creator_id == 0 || !proto_group_name_is_valid(row->name) ||
        row->member_ids.len % 8u != 0 || count > PROTO_MAX_GROUP_MEMBERS) {
        return false;
    }
    uint64_t previous = 0;
    for (size_t i = 0; i < count; i++) {
        uint64_t id = proto_ids_at(row->member_ids, i);
        if (id <= previous) {
            return false;
        }
        previous = id;
    }
    return true;
}

static void hub_load_user_group_row(const SdbUserGroup *row, void *userdata) {
    HubGroupLoad *load = userdata;
    Hub *hub = load->hub;
    if (!hub_group_row_is_valid(row) || hub->user_group_count >= HUB_MAX_USER_GROUPS) {
        load->skipped++;
        return;
    }
    HubUserGroup *g = &hub->user_groups[hub->user_group_count++];
    memset(g, 0, sizeof(*g));
    g->id = row->id;
    g->creator_id = row->creator_id;
    hub_copy_group_name(g, row->name);
    g->member_count = (uint32_t)(row->member_ids.len / 8u);
    for (uint32_t i = 0; i < g->member_count; i++) {
        g->member_ids[i] = proto_ids_at(row->member_ids, i);
    }
}

ErrCode hub_load_user_groups(Hub *hub) {
    HubGroupLoad load = {.hub = hub, .skipped = 0};
    ErrCode err = sdb_load_user_groups(hub->db, hub_load_user_group_row, &load);
    if (load.skipped > 0) {
        LOG_WARN("skipped %u malformed user group row(s)", (unsigned)load.skipped);
    }
    for (uint32_t i = 0; i < hub->user_count; i++) {
        hub_note_status_expiry(hub, hub->users[i].profile.status_expires_at_ms);
    }
    return err;
}

// A deleted account leaves every group; groups it created go with it.
void hub_user_groups_forget_user(Hub *hub, uint64_t user_id) {
    uint32_t i = 0;
    while (i < hub->user_group_count) {
        HubUserGroup *g = &hub->user_groups[i];
        if (g->creator_id == user_id) {
            if (hub_group_delete(hub, (int32_t)i) != ERR_OK) {
                i++;  // Logged by the db layer; keep going.
            }
            continue;
        }
        for (uint32_t m = 0; m < g->member_count; m++) {
            if (g->member_ids[m] != user_id) {
                continue;
            }
            memmove(&g->member_ids[m], &g->member_ids[m + 1u], (g->member_count - m - 1u) * sizeof(uint64_t));
            g->member_count--;
            uint8_t wire[PROTO_MAX_GROUP_MEMBERS * 8u];
            proto_ids_write(g->member_ids, g->member_count, wire);
            sdb_update_user_group(hub->db, g->id, str_make(g->name, g->name_len),
                                  bytes_make(wire, (size_t)g->member_count * 8u));
            hub_broadcast_user_group(hub, g, false);
            break;
        }
        i++;
    }
}

// ===========================================================================
// Device links
// ===========================================================================

static HubDeviceLink *hub_find_device_link(Hub *hub, uint64_t link_id) {
    for (uint32_t i = 0; i < HUB_MAX_DEVICE_LINKS; i++) {
        if (hub->device_links[i].link_id == link_id && link_id != 0) {
            return &hub->device_links[i];
        }
    }
    return NULL;
}

static void hub_send_link_to_serial(Hub *hub, uint64_t serial, const Packet *p) {
    HubConn *conn = (serial != 0) ? hub_find_conn_by_serial(hub, serial) : NULL;
    if (conn != NULL && !conn->should_close) {
        hub_send(conn, p);
    }
}

static Packet hub_link_cancel_packet(uint64_t link_id) {
    Packet p = {0};
    p.type = PACKET_DEVICE_LINK;
    p.data.device_link.link_id = link_id;
    p.data.device_link.step = PROTO_LINK_CANCEL;
    return p;
}

// Tells every chat connection of the account except `except` serial(s).
static void hub_send_link_to_others(Hub *hub, int32_t index, uint64_t except_a, uint64_t except_b, const Packet *p) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *other = hub->conns[i];
        if (other->user_index == index && !other->is_data && !other->should_close && other->serial != except_a &&
            other->serial != except_b) {
            hub_send(other, p);
        }
    }
}

static void hub_link_free(HubDeviceLink *link) {
    memset(link, 0, sizeof(*link));
}

static ErrCode hub_link_request(Hub *hub, HubConn *conn, const Packet *p) {
    uint64_t link_id = p->data.device_link.link_id;
    HubDeviceLink *slot = NULL;
    for (uint32_t i = 0; i < HUB_MAX_DEVICE_LINKS && slot == NULL; i++) {
        if (hub->device_links[i].link_id == 0) {
            slot = &hub->device_links[i];
        }
    }
    if (hub_find_device_link(hub, link_id) != NULL || slot == NULL) {
        hub_send_error(conn, PROTO_ERR_BUSY, 0);
        return ERR_OK;
    }
    if (hub->users[conn->user_index].online_count < 2u) {
        hub_send_error(conn, PROTO_ERR_PEER_OFFLINE, 0);  // No signed-in device to pair with.
        return ERR_OK;
    }
    slot->link_id = link_id;
    slot->user_index = conn->user_index;
    slot->requester_serial = conn->serial;
    slot->deadline_ms = link_now_ms() + HUB_DEVICE_LINK_TTL_MS;
    hub_send_link_to_others(hub, conn->user_index, conn->serial, 0, p);
    return ERR_OK;
}

// The first device to OFFER becomes the responder; the others close their prompt.
static void hub_link_offer(Hub *hub, HubConn *conn, HubDeviceLink *link, const Packet *p) {
    if (link->responder_serial != 0 || conn->serial == link->requester_serial) {
        return;
    }
    link->responder_serial = conn->serial;
    hub_send_link_to_serial(hub, link->requester_serial, p);
    Packet cancel = hub_link_cancel_packet(link->link_id);
    hub_send_link_to_others(hub, link->user_index, link->requester_serial, link->responder_serial, &cancel);
}

static void hub_link_cancel(Hub *hub, HubDeviceLink *link, uint64_t from_serial) {
    Packet cancel = hub_link_cancel_packet(link->link_id);
    if (link->responder_serial == 0) {
        hub_send_link_to_others(hub, link->user_index, from_serial, 0, &cancel);  // Every prompt.
    } else {
        uint64_t other = (from_serial == link->requester_serial) ? link->responder_serial : link->requester_serial;
        hub_send_link_to_serial(hub, other, &cancel);
    }
    hub_link_free(link);
}

ErrCode hub_handle_device_link(Hub *hub, HubConn *conn, const Packet *p) {
    if (p->data.device_link.step == PROTO_LINK_REQUEST) {
        return hub_take_token(hub, conn, 0) ? hub_link_request(hub, conn, p) : ERR_OK;
    }
    HubDeviceLink *link = hub_find_device_link(hub, p->data.device_link.link_id);
    if (link == NULL || link->user_index != conn->user_index) {
        return ERR_OK;  // Expired, finished, or not this account's: dropped quietly.
    }
    bool is_requester = conn->serial == link->requester_serial;
    bool is_responder = conn->serial == link->responder_serial;
    switch (p->data.device_link.step) {
    case PROTO_LINK_OFFER:
        hub_link_offer(hub, conn, link, p);
        break;
    case PROTO_LINK_REVEAL:
        if (is_requester) {
            hub_send_link_to_serial(hub, link->responder_serial, p);
        }
        break;
    case PROTO_LINK_PAYLOAD:
        if (is_responder) {
            hub_send_link_to_serial(hub, link->requester_serial, p);
            hub_link_free(link);  // Done: the new device has what it needs.
        }
        break;
    case PROTO_LINK_CANCEL:
        if (is_requester || is_responder || link->responder_serial == 0) {
            hub_link_cancel(hub, link, conn->serial);
        }
        break;
    case PROTO_LINK_REQUEST:
        break;  // Handled above.
    }
    return ERR_OK;
}

void hub_account_on_conn_close(Hub *hub, const HubConn *conn) {
    for (uint32_t i = 0; i < HUB_MAX_DEVICE_LINKS; i++) {
        HubDeviceLink *link = &hub->device_links[i];
        if (link->link_id != 0 && (link->requester_serial == conn->serial || link->responder_serial == conn->serial)) {
            hub_link_cancel(hub, link, conn->serial);
        }
    }
}

// ===========================================================================
// Status expiry
// ===========================================================================

void hub_note_status_expiry(Hub *hub, int64_t expires_at_ms) {
    if (expires_at_ms > 0 && (hub->next_status_expiry_ms == 0 || expires_at_ms < hub->next_status_expiry_ms)) {
        hub->next_status_expiry_ms = expires_at_ms;
    }
}

// Clears the status text and emoji, keeps everything else.
static void hub_expire_status(Hub *hub, HubUser *user) {
    HubProfile *profile = &user->profile;
    ProfileExtras extras = {0};
    if (profile->extras_len > 0) {
        proto_profile_extras_decode(bytes_make(profile->extras_wire, profile->extras_len), &extras);
    }
    extras.status_emoji = str_make(NULL, 0);
    extras.status_expires_at_ms = 0;
    Packet change = {0};
    change.type = PACKET_SET_PROFILE;
    change.data.set_profile.display_name = str_make(profile->display_name, profile->display_name_len);
    change.data.set_profile.status = str_make(NULL, 0);
    change.data.set_profile.bio = str_make(profile->bio, profile->bio_len);
    change.data.set_profile.extras = extras;
    ErrCode err = hub_profile_apply(hub, user, &change);
    if (err != ERR_OK) {
        LOG_WARN("could not clear an expired status: %s", err_str(err));
        profile->status_expires_at_ms = 0;  // Do not retry every iteration.
    }
}

static void hub_check_status_expiry(Hub *hub) {
    int64_t now = hub_wall_clock_ms();
    if (hub->next_status_expiry_ms == 0 || now < hub->next_status_expiry_ms) {
        return;
    }
    hub->next_status_expiry_ms = 0;
    for (uint32_t i = 0; i < hub->user_count; i++) {
        HubUser *user = &hub->users[i];
        int64_t expires = user->profile.status_expires_at_ms;
        if (expires > 0 && expires <= now) {
            hub_expire_status(hub, user);
        }
        hub_note_status_expiry(hub, user->profile.status_expires_at_ms);
    }
}

void hub_account_tick(Hub *hub, int64_t now_mono_ms) {
    for (uint32_t i = 0; i < HUB_MAX_DEVICE_LINKS; i++) {
        HubDeviceLink *link = &hub->device_links[i];
        if (link->link_id != 0 && now_mono_ms >= link->deadline_ms) {
            Packet cancel = hub_link_cancel_packet(link->link_id);
            hub_send_link_to_others(hub, link->user_index, 0, 0, &cancel);
            hub_link_free(link);
        }
    }
    hub_check_status_expiry(hub);
}

void hub_account_free(Hub *hub) {
    for (uint32_t i = 0; hub->users != NULL && i < hub->user_count; i++) {
        free(hub->users[i].profile.extras_wire);
        hub->users[i].profile.extras_wire = NULL;
    }
    free(hub->user_groups);
    hub->user_groups = NULL;
}
