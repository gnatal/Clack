// Hub lifecycle, state tables and the poll() event loop.

#include "hub.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"

#define HUB_POLL_MAX_WAIT_MS 1000
#define HUB_LISTEN_BACKLOG   512
#define HUB_MAX_ACCEPTS_PER_ITERATION 64u

// ===========================================================================
// Bit sets and lookups
// ===========================================================================

bool hub_bit_get(const uint8_t *bits, uint32_t index) {
    return (bits[index / 8u] & (uint8_t)(1u << (index % 8u))) != 0;
}

void hub_bit_set(uint8_t *bits, uint32_t index, bool value) {
    uint8_t mask = (uint8_t)(1u << (index % 8u));
    if (value) {
        bits[index / 8u] |= mask;
    } else {
        bits[index / 8u] &= (uint8_t)~mask;
    }
}

// Both tables are sorted by id because ids only ever grow (AUTOINCREMENT).
int32_t hub_find_user_by_id(const Hub *hub, uint64_t id) {
    uint32_t lo = 0;
    uint32_t hi = hub->user_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (hub->users[mid].id < id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return (lo < hub->user_count && hub->users[lo].id == id) ? (int32_t)lo : -1;
}

int32_t hub_find_channel_by_id(const Hub *hub, uint64_t id) {
    uint32_t lo = 0;
    uint32_t hi = hub->channel_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (hub->channels[mid].id < id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return (lo < hub->channel_count && hub->channels[lo].id == id) ? (int32_t)lo : -1;
}

// Linear scans: names are looked up only on AUTH, INVITE and CREATE, which
// are rate limited and rare compared to messages.
int32_t hub_find_user_by_name(const Hub *hub, StrSlice name) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (str_equals(str_make(hub->users[i].name, hub->users[i].name_len), name)) {
            return (int32_t)i;
        }
    }
    return -1;
}

int32_t hub_find_channel_by_name(const Hub *hub, StrSlice name) {
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        // DMs have no name; a deleted channel's name is free again (Part 16).
        bool is_named = !hub->channels[i].is_dm && !hub->channels[i].is_group_dm && !hub->channels[i].is_deleted;
        if (is_named && str_equals(str_make(hub->channels[i].name, hub->channels[i].name_len), name)) {
            return (int32_t)i;
        }
    }
    return -1;
}

bool hub_is_member(const Hub *hub, int32_t user_index, int32_t channel_index) {
    if (user_index < 0 || channel_index < 0 || (uint32_t)user_index >= hub->user_count ||
        (uint32_t)channel_index >= hub->channel_count) {
        return false;
    }
    return hub_bit_get(hub->users[user_index].channel_bits, (uint32_t)channel_index);
}

void hub_set_membership(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member) {
    if (user_index < 0 || channel_index < 0 || (uint32_t)user_index >= hub->user_count ||
        (uint32_t)channel_index >= hub->channel_count) {
        return;
    }
    HubChannel *channel = &hub->channels[channel_index];
    uint8_t *bits = hub->users[user_index].channel_bits;
    bool was_member = hub_bit_get(bits, (uint32_t)channel_index);
    if (was_member == is_member) {
        return;
    }
    hub_bit_set(bits, (uint32_t)channel_index, is_member);
    if (is_member) {
        channel->member_count++;
    } else if (channel->member_count > 0) {
        channel->member_count--;
    }
}

// Whether the group DM's members are exactly `member_ids` (ascending).
static bool hub_group_dm_matches(const Hub *hub, int32_t channel_index, const uint64_t *member_ids, size_t count) {
    if (hub->channels[channel_index].member_count != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!hub_is_member(hub, hub_find_user_by_id(hub, member_ids[i]), channel_index)) {
            return false;
        }
    }
    return true;
}

int32_t hub_find_group_dm(const Hub *hub, const uint64_t *member_ids, size_t count) {
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        const HubChannel *ch = &hub->channels[i];
        if (ch->is_group_dm && !ch->is_deleted && hub_group_dm_matches(hub, (int32_t)i, member_ids, count)) {
            return (int32_t)i;
        }
    }
    return -1;
}

// ===========================================================================
// State tables
// ===========================================================================

ErrCode hub_append_user(Hub *hub, uint64_t id, StrSlice name, const uint8_t *token_hash,
                        int32_t *out_index) {
    if (hub->user_count >= HUB_MAX_USERS) {
        return ERR_LIMIT_REACHED;
    }
    bool is_sorted = hub->user_count == 0 || hub->users[hub->user_count - 1].id < id;
    if (id == 0 || !is_sorted || !proto_user_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    HubUser *user = &hub->users[hub->user_count];
    memset(user, 0, sizeof(*user));
    user->id = id;
    memcpy(user->name, name.ptr, name.len);
    user->name_len = name.len;
    memcpy(user->token_hash, token_hash, SDB_TOKEN_HASH_BYTES);
    rate_bucket_init(&user->bucket, &hub->config.live.user_rate, link_now_ms());
    RateLimit key_rate = {.burst = HUB_SENDER_KEY_BURST, .per_second = HUB_SENDER_KEY_PER_SECOND};
    rate_bucket_init(&user->sender_key_bucket, &key_rate, link_now_ms());
    *out_index = (int32_t)hub->user_count;
    hub->user_count++;
    return ERR_OK;
}

// The next free slot for a channel with this id (ids must keep increasing).
static HubChannel *hub_channel_slot(Hub *hub, uint64_t id, ErrCode *out_err) {
    if (hub->channel_count >= HUB_MAX_CHANNELS) {
        *out_err = ERR_LIMIT_REACHED;
        return NULL;
    }
    bool is_sorted = hub->channel_count == 0 || hub->channels[hub->channel_count - 1].id < id;
    if (id == 0 || !is_sorted) {
        *out_err = ERR_INVALID_ARG;
        return NULL;
    }
    HubChannel *channel = &hub->channels[hub->channel_count];
    memset(channel, 0, sizeof(*channel));
    channel->id = id;
    *out_err = ERR_OK;
    return channel;
}

ErrCode hub_append_channel(Hub *hub, uint64_t id, StrSlice name, int32_t *out_index) {
    if (!proto_channel_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    HubChannel *channel = hub_channel_slot(hub, id, &err);
    if (channel == NULL) {
        return err;
    }
    memcpy(channel->name, name.ptr, name.len);
    channel->name_len = name.len;
    *out_index = (int32_t)hub->channel_count;
    hub->channel_count++;
    return ERR_OK;
}

ErrCode hub_append_dm_channel(Hub *hub, uint64_t id, uint64_t lo, uint64_t hi, int32_t *out_index) {
    bool are_users_known = hub_find_user_by_id(hub, lo) >= 0 && hub_find_user_by_id(hub, hi) >= 0;
    if (lo == 0 || lo > hi || !are_users_known || hub_find_dm(hub, lo, hi) >= 0) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = ERR_OK;
    HubChannel *channel = hub_channel_slot(hub, id, &err);
    if (channel == NULL) {
        return err;
    }
    channel->is_dm = true;
    channel->dm_user_ids[0] = lo;
    channel->dm_user_ids[1] = hi;
    *out_index = (int32_t)hub->channel_count;
    hub->channel_count++;
    return ERR_OK;
}

ErrCode hub_append_group_dm_channel(Hub *hub, uint64_t id, int32_t *out_index) {
    ErrCode err = ERR_OK;
    HubChannel *channel = hub_channel_slot(hub, id, &err);
    if (channel == NULL) {
        return err;
    }
    channel->is_group_dm = true;
    channel->visibility = PROTO_VISIBILITY_PRIVATE;
    *out_index = (int32_t)hub->channel_count;
    hub->channel_count++;
    return ERR_OK;
}

int32_t hub_find_dm(const Hub *hub, uint64_t user_a, uint64_t user_b) {
    uint64_t lo = (user_a < user_b) ? user_a : user_b;
    uint64_t hi = (user_a < user_b) ? user_b : user_a;
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        const HubChannel *ch = &hub->channels[i];
        if (ch->is_dm && ch->dm_user_ids[0] == lo && ch->dm_user_ids[1] == hi) {
            return (int32_t)i;
        }
    }
    return -1;
}

// --- Startup load: rows from disk are validated like network input. ---

static void hub_load_user_row(const SdbUser *row, void *userdata) {
    Hub *hub = userdata;
    int32_t index = -1;
    if (row->remote_global_id != 0) {
        // Part 16: a federated person; the same checks as when they arrived.
        if (hub_append_remote_user(hub, row->id, row->name, row->remote_global_id, &index) != ERR_OK) {
            LOG_WARN("skipping invalid stored remote user (id %llu)", (unsigned long long)row->id);
            return;
        }
        if (row->has_e2ee_key && e2ee_bundle_verify(&row->e2ee_key)) {
            hub->users[index].has_e2ee_key = true;
            hub->users[index].e2ee_key = row->e2ee_key;
        }
        return;
    }
    if (hub_append_user(hub, row->id, row->name, row->token_hash, &index) != ERR_OK) {
        LOG_WARN("skipping invalid stored user (id %llu)", (unsigned long long)row->id);
        return;
    }
    hub_user_load_profile(&hub->users[index], row);
    // Fail closed: an unknown stored kind is the most restricted guest.
    ProtoGuestKind kind = PROTO_GUEST_SINGLE;
    if (row->guest_kind == (uint8_t)PROTO_GUEST_NONE) {
        kind = PROTO_GUEST_NONE;
    } else if (row->guest_kind == (uint8_t)PROTO_GUEST_MULTI) {
        kind = PROTO_GUEST_MULTI;
    }
    hub->users[index].guest_kind = kind;
    if (row->has_e2ee_key) {
        hub->users[index].has_e2ee_key = true;
        hub->users[index].e2ee_key = row->e2ee_key;
    }
}

// Part 16: what a named channel row adds (rows from disk are untrusted).
static void hub_load_channel_extras(HubChannel *channel, const SdbChannel *row) {
    channel->visibility = (row->visibility == 0u) ? PROTO_VISIBILITY_PUBLIC : PROTO_VISIBILITY_PRIVATE;
    channel->is_archived = row->is_archived;
    if (proto_topic_is_valid(row->topic)) {
        memcpy(channel->topic, row->topic.ptr, row->topic.len);
        channel->topic_len = row->topic.len;
    }
    if (proto_description_is_valid(row->description)) {
        memcpy(channel->description, row->description.ptr, row->description.len);
        channel->description_len = row->description.len;
    }
}

static ErrCode hub_load_channel_kind(Hub *hub, const SdbChannel *row, int32_t *out_index) {
    bool is_dm = row->kind == 1u || row->dm_user_ids[0] != 0 || row->dm_user_ids[1] != 0;
    if (row->is_deleted) {
        // Kept as a tombstone slot so ids stay sorted; it has no members.
        ErrCode err = hub_append_group_dm_channel(hub, row->id, out_index);
        if (err == ERR_OK) {
            hub->channels[*out_index].is_deleted = true;
        }
        return err;
    }
    if (is_dm) {
        return hub_append_dm_channel(hub, row->id, row->dm_user_ids[0], row->dm_user_ids[1], out_index);
    }
    if (row->kind == 2u) {
        return hub_append_group_dm_channel(hub, row->id, out_index);
    }
    ErrCode err = hub_append_channel(hub, row->id, row->name, out_index);
    if (err == ERR_OK) {
        hub->channels[*out_index].creator_id = row->creator_id;
        hub_load_channel_extras(&hub->channels[*out_index], row);
    }
    return err;
}

static void hub_load_channel_row(const SdbChannel *row, void *userdata) {
    Hub *hub = userdata;
    int32_t index = -1;
    ErrCode err = hub_load_channel_kind(hub, row, &index);
    if (err != ERR_OK) {
        LOG_WARN("skipping invalid stored channel (id %llu)", (unsigned long long)row->id);
        return;
    }
    hub->channels[index].member_epoch = row->member_epoch;
    hub->channels[index].created_at_ms = row->created_at_ms;
}

static void hub_load_member_row(uint64_t channel_id, uint64_t user_id, void *userdata) {
    Hub *hub = userdata;
    int32_t ch = hub_find_channel_by_id(hub, channel_id);
    int32_t user = hub_find_user_by_id(hub, user_id);
    if (ch < 0 || hub->channels[ch].is_deleted) {
        return;
    }
    // A DM's members are its two users and nobody else, whatever the rows say.
    bool is_allowed = !hub->channels[ch].is_dm || hub->channels[ch].dm_user_ids[0] == user_id ||
                      hub->channels[ch].dm_user_ids[1] == user_id;
    if (is_allowed && user >= 0) {
        hub_set_membership(hub, ch, user, true);
    }
}

static ErrCode hub_ensure_default_channel(Hub *hub) {
    StrSlice name = str_from_cstr(HUB_DEFAULT_CHANNEL);
    if (hub_find_channel_by_name(hub, name) >= 0) {
        return ERR_OK;
    }
    uint64_t id = 0;
    int32_t index = -1;
    ErrCode err = sdb_insert_channel(hub->db, name, 0, (uint8_t)PROTO_VISIBILITY_PUBLIC, hub_wall_clock_ms(), &id);
    if (err == ERR_OK) {
        err = hub_append_channel(hub, id, name, &index);
    }
    if (err == ERR_OK) {
        hub->channels[index].visibility = PROTO_VISIBILITY_PUBLIC;
        hub->channels[index].created_at_ms = hub_wall_clock_ms();
    }
    return err;
}

static void hub_assign_global_ids(Hub *hub) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (!hub->users[i].is_remote) {  // Remote people keep their home hub's id.
            hub->users[i].global_id = hub_global_user_id(hub->identity.public_key, hub->users[i].id);
        }
    }
}

static ErrCode hub_load_state(Hub *hub) {
    ErrCode err = sdb_load_users(hub->db, hub_load_user_row, hub);
    if (err == ERR_OK) {
        err = sdb_load_channels(hub->db, hub_load_channel_row, hub);
    }
    if (err == ERR_OK) {
        err = sdb_load_members(hub->db, hub_load_member_row, hub);
    }
    if (err == ERR_OK) {
        err = hub_ensure_default_channel(hub);
    }
    if (err == ERR_OK) {
        err = hub_load_emotes(hub);
    }
    if (err == ERR_OK) {
        err = hub_load_user_groups(hub);  // Part 15; also finds the next status expiry.
    }
    if (err == ERR_OK) {
        err = hub_load_keys(hub);
    }
    if (err == ERR_OK) {
        hub_assign_global_ids(hub);  // Part 16: needs the hub identity (above).
        err = hub_load_docs(hub);
    }
    if (err == ERR_OK) {
        err = sdb_prune_sessions(hub->db, 0, hub_wall_clock_ms(), 0);  // Expired ones.
    }
    if (err == ERR_OK) {
        LOG_INFO("hub state: %u users, %u channels, %u emotes", (unsigned)hub->user_count,
                 (unsigned)hub->channel_count, (unsigned)hub->emote_count);
    }
    return err;
}

// ===========================================================================
// Connections
// ===========================================================================

static void hub_conn_destroy(Hub *hub, HubConn **conn_ptr) {
    HubConn *conn = *conn_ptr;
    if (conn->link != NULL && link_has_pending_tx(conn->link)) {
        // Best effort: lets a final ERROR (e.g. "name taken") reach the client.
        link_flush(conn->link);
    }
    link_destroy(&conn->link);
    hub_conn_release_transfers(hub, conn);
    hub_call_on_conn_close(hub, conn);
    if (conn->user_index >= 0 && !conn->is_data) {
        HubUser *user = &hub->users[conn->user_index];
        user->online_count--;
        hub_refresh_presence(hub, conn->user_index, NULL, conn);
    }
    hub_account_on_conn_close(hub, conn);
    if (conn->is_fed) {
        hub_fed_on_conn_close(hub, conn);
    }
    free(conn);
    *conn_ptr = NULL;
}

static void hub_accept_one(Hub *hub, int fd) {
    if (hub->conn_count >= HUB_MAX_CONNS || link_configure_socket(fd) != ERR_OK) {
        close(fd);
        return;
    }
    HubConn *conn = calloc(1, sizeof(*conn));
    if (conn == NULL) {
        close(fd);
        return;
    }
    int64_t now = link_now_ms();
    conn->serial = ++hub->next_conn_serial;
    conn->user_index = -1;
    conn->totp_user_index = -1;
    conn->download_fd = -1;
    hub_productivity_init_conn(conn, now);
    // The whole handshake plus AUTH must finish in this window, so idle
    // sockets cannot hold connection slots.
    conn->auth_deadline_ms = now + LINK_HANDSHAKE_TIMEOUT_MS;
    ErrCode err = link_create(fd, CRYPTO_ROLE_SERVER, PROTO_DIR_TO_SERVER, &hub->identity,
                              HUB_TX_BUFFER_BYTES, now, &conn->link);
    if (err != ERR_OK) {
        close(fd);
        free(conn);
        return;
    }
    if (hub->tls_ctx != NULL) {
        // TLS 1.3 outside, the signed Clack handshake inside (Part 13).
        TlsConn *tls = NULL;
        err = tls_conn_create(hub->tls_ctx, fd, true, NULL, &tls);
        if (err == ERR_OK) {
            err = link_attach_tls(conn->link, &tls);
        }
        tls_conn_destroy(&tls);
        if (err != ERR_OK) {
            link_destroy(&conn->link);  // Closes fd.
            free(conn);
            return;
        }
    }
    hub->metrics.connections_accepted_total++;
    hub->conns[hub->conn_count++] = conn;
}

static void hub_accept_pending(Hub *hub, int listen_fd) {
    for (uint32_t i = 0; i < HUB_MAX_ACCEPTS_PER_ITERATION; i++) {
        int fd = accept(listen_fd, NULL, NULL);
        if (fd < 0) {
            return;  // EAGAIN: nothing more to accept.
        }
        hub_accept_one(hub, fd);
    }
}

typedef struct {
    Hub *hub;
    HubConn *conn;
} HubDispatch;

static ErrCode hub_on_packet(void *ctx, const Packet *packet) {
    HubDispatch *d = ctx;
    return hub_handle_packet(d->hub, d->conn, packet);
}

// Part 16: only links we dialed check the peer here (see hub_fed.c).
static ErrCode hub_on_secured(void *ctx, const LinkPeer *peer) {
    HubDispatch *d = ctx;
    return hub_fed_on_secured(d->hub, d->conn, peer);
}

static void hub_service_conn(Hub *hub, HubConn *conn, short revents) {
    if (conn->should_close) {
        return;
    }
    ErrCode err = ERR_OK;
    if (!conn->is_auth_pending && link_has_buffered_rx(conn->link)) {
        revents |= POLLIN;  // TLS holds decrypted bytes poll() cannot see.
    }
    if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        HubDispatch dispatch = {.hub = hub, .conn = conn};
        LinkHandlers handlers = {.on_secured = conn->is_fed ? hub_on_secured : NULL, .on_packet = hub_on_packet,
                                 .ctx = &dispatch};
        err = link_read(conn->link, &handlers);
    }
    if (err != ERR_OK) {
        if (err == ERR_CRYPTO && link_uses_tls(conn->link) && !link_is_secure(conn->link)) {
            hub->metrics.tls_handshake_failures_total++;
        }
        hub_close_conn_later(conn, err);
    }
}

// Removes closed connections. Runs only between dispatches, so no handler
// ever sees a connection freed underneath it.
static void hub_sweep_closed(Hub *hub) {
    uint32_t i = 0;
    while (i < hub->conn_count) {
        HubConn *conn = hub->conns[i];
        if (!conn->should_close) {
            i++;
            continue;
        }
        if (conn->close_reason != ERR_PEER_CLOSED) {
            LOG_INFO("closing connection: %s", err_str(conn->close_reason));
        }
        hub->conns[i] = hub->conns[hub->conn_count - 1];
        hub->conns[hub->conn_count - 1] = NULL;
        hub->conn_count--;
        hub_conn_destroy(hub, &conn);
    }
}

static void hub_check_deadlines(Hub *hub, int64_t now) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        // A connection whose password is on the worker is waiting on us,
        // not stalling: the worker always answers.
        if (conn->user_index < 0 && !conn->is_auth_pending && now >= conn->auth_deadline_ms) {
            hub_close_conn_later(conn, ERR_TIMEOUT);
        }
    }
    hub_account_tick(hub, now);
    hub_fed_tick(hub, now);
    hub_call_check_deadlines(hub, now);
    hub_scheduled_tick(hub);
}

// Flushes output and streams pending bootstrap state for every connection.
static void hub_flush_all(Hub *hub) {
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        HubConn *conn = hub->conns[i];
        if (conn->should_close) {
            continue;
        }
        hub_pump_bootstrap(hub, conn);
        hub_pump_directory(hub, conn);  // Part 16: CHANNEL_LIST_PUBLIC.
        hub_pump_download(hub, conn);
        if (link_has_pending_tx(conn->link)) {
            ErrCode err = link_flush(conn->link);
            if (err != ERR_OK) {
                hub_close_conn_later(conn, err);
            }
        }
    }
}

// ===========================================================================
// Event loop
// ===========================================================================

static short hub_conn_poll_events(const HubConn *conn) {
    short events = 0;
    // Back-pressure: stop reading from a client whose output is backing up,
    // so requests (e.g. SYNC floods) cannot outrun its own download speed.
    // Nor while its AUTH is on the worker: nothing may overtake it.
    if (!conn->is_auth_pending &&
        link_tx_free(conn->link) >= HUB_LIVE_RESERVE_BYTES + LINK_MAX_WIRE_PACKET_BYTES) {
        events |= POLLIN;
    }
    if (link_has_pending_tx(conn->link) || link_wants_write(conn->link)) {
        events |= POLLOUT;
    }
    return events;
}

static int hub_poll_timeout(const Hub *hub, int64_t now) {
    int64_t wait = HUB_POLL_MAX_WAIT_MS;
    int64_t call_deadline = hub_call_next_deadline(hub);
    if (call_deadline != INT64_MAX && call_deadline - now < wait) {
        wait = call_deadline - now;
    }
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        const HubConn *conn = hub->conns[i];
        if (conn->user_index < 0 && !conn->is_auth_pending && conn->auth_deadline_ms - now < wait) {
            wait = conn->auth_deadline_ms - now;
        }
        bool is_booting = conn->user_index >= 0 && (conn->boot_phase != BOOT_DONE || conn->is_listing_directory);
        if (is_booting && !link_has_pending_tx(conn->link)) {
            wait = 0;  // Bootstrap can make progress right away.
        }
        if (hub_conn_has_download_work(conn) &&
            link_tx_free(conn->link) >= LINK_MAX_WIRE_PACKET_BYTES) {
            wait = 0;  // More of a download fits in the buffer now.
        }
        if (!conn->is_auth_pending && link_has_buffered_rx(conn->link)) {
            wait = 0;  // TLS already decrypted more input.
        }
    }
    int64_t fed_deadline = hub_fed_next_deadline(hub);
    if (fed_deadline != INT64_MAX && fed_deadline - now < wait) {
        wait = fed_deadline - now;
    }
    int64_t admin_deadline = hub_admin_next_deadline(hub);
    if (admin_deadline != INT64_MAX && admin_deadline - now < wait) {
        wait = admin_deadline - now;
    }
    if (hub->next_scheduled_wall_ms > 0) {
        int64_t sched_left = hub->next_scheduled_wall_ms - hub_wall_clock_ms();
        if (sched_left < wait) {
            wait = sched_left;
        }
    }
    if (hub->next_status_expiry_ms > 0) {
        int64_t status_left = hub->next_status_expiry_ms - hub_wall_clock_ms();
        if (status_left < wait) {
            wait = status_left;
        }
    }
    return (wait < 0) ? 0 : (int)wait;
}

// Finishes the requests the worker threads have answered.
static void hub_drain_worker(Hub *hub) {
    HubJob job = {0};
    while (hub_worker_poll(hub->worker, &job)) {
        if (job.type == HUB_JOB_NORMALIZE_AVATAR) {
            hub_profile_on_result(hub, &job);
        } else if (job.type == HUB_JOB_CHANGE_PASSWORD || job.type == HUB_JOB_VERIFY_FOR_ACTION) {
            hub_account_on_result(hub, &job);
        } else {
            hub_auth_on_result(hub, &job);
        }
        hub_job_release(&job);
    }
}

static void hub_iterate(Hub *hub, struct pollfd *fds, HubConn **polled) {
    nfds_t count = 0;
    fds[count++] = (struct pollfd){.fd = hub->wake_read_fd, .events = POLLIN};
    fds[count++] = (struct pollfd){.fd = hub->listen_fd, .events = POLLIN};
    nfds_t v6_slot = (nfds_t)-1;
    if (hub->listen_fd_v6 >= 0) {
        v6_slot = count;
        fds[count++] = (struct pollfd){.fd = hub->listen_fd_v6, .events = POLLIN};
    }
    nfds_t udp_slot = (nfds_t)-1;
    if (hub->udp_fd >= 0) {
        udp_slot = count;
        fds[count++] = (struct pollfd){.fd = hub->udp_fd, .events = POLLIN};
    }
    nfds_t admin_start = count;
    nfds_t admin_count = hub_admin_poll_fds(hub, &fds[count]);
    count += admin_count;
    nfds_t fed_start = count;
    nfds_t fed_count = hub_fed_poll_fds(hub, &fds[count]);
    count += fed_count;
    nfds_t conn_start = count;
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        polled[count] = hub->conns[i];
        fds[count++] = (struct pollfd){.fd = link_fd(hub->conns[i]->link),
                                       .events = hub_conn_poll_events(hub->conns[i])};
    }
    if (poll(fds, count, hub_poll_timeout(hub, link_now_ms())) < 0 && errno != EINTR) {
        LOG_ERROR("poll failed (errno %d)", errno);
        return;
    }
    if ((fds[0].revents & POLLIN) != 0) {
        uint8_t sink[64];
        while (read(hub->wake_read_fd, sink, sizeof(sink)) > 0) {
        }
    }
    if (udp_slot != (nfds_t)-1 && (fds[udp_slot].revents & POLLIN) != 0) {
        hub_call_on_udp_readable(hub);
    }
    hub_drain_worker(hub);
    // Connections accepted below are appended after the polled range, so the
    // fds <-> polled mapping stays valid for this iteration.
    for (nfds_t i = conn_start; i < count; i++) {
        if (fds[i].revents != 0 || link_has_buffered_rx(polled[i]->link)) {
            hub_service_conn(hub, polled[i], fds[i].revents);
        }
    }
    hub_admin_on_poll(hub, &fds[admin_start], admin_count, link_now_ms());
    hub_fed_on_poll(hub, &fds[fed_start], fed_count);  // Finished connects become links.
    if ((fds[1].revents & POLLIN) != 0) {
        hub_accept_pending(hub, hub->listen_fd);
    }
    if (v6_slot != (nfds_t)-1 && (fds[v6_slot].revents & POLLIN) != 0) {
        hub_accept_pending(hub, hub->listen_fd_v6);
    }
    hub_flush_all(hub);
    hub_check_deadlines(hub, link_now_ms());
    hub_sweep_closed(hub);
    if (atomic_exchange(&hub->should_reload, false)) {
        hub_reload(hub);
    }
    hub_maintenance(hub, link_now_ms());
}

ErrCode hub_run(Hub *hub) {
    if (hub == NULL) {
        return ERR_INVALID_ARG;
    }
    // +3 for the wake pipe, TCP listener, and UDP call relay; then the admin
    // listener and its connections.
    size_t slots = HUB_MAX_CONNS + 4u + HUB_ADMIN_MAX_CONNS + HUB_MAX_FED_PEERS;
    struct pollfd *fds = calloc(slots, sizeof(*fds));
    HubConn **polled = calloc(slots, sizeof(*polled));
    if (fds == NULL || polled == NULL) {
        free(fds);
        free(polled);
        return ERR_OUT_OF_MEMORY;
    }
    LOG_INFO("hub listening on port %u%s", (unsigned)hub->port, (hub->tls_ctx != NULL) ? " (TLS 1.3)" : "");
    while (!atomic_load(&hub->should_stop)) {
        hub_iterate(hub, fds, polled);
    }
    free(fds);
    free(polled);
    return ERR_OK;
}

// ===========================================================================
// Lifecycle
// ===========================================================================

static uint16_t hub_sockaddr_port(const struct sockaddr_storage *addr) {
    if (addr->ss_family == AF_INET6) {
        return ntohs(((const struct sockaddr_in6 *)(const void *)addr)->sin6_port);
    }
    return ntohs(((const struct sockaddr_in *)(const void *)addr)->sin_port);
}

// Binds and listens on one resolved address. Returns the fd or -1 (errno set).
static int hub_listen_on(const struct addrinfo *ai, int backlog) {
    int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) {
        return -1;
    }
    int one = 1;
    int zero = 0;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    // Inherit TCP_NODELAY on accepted connections right away (Part 8).
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    if (ai->ai_family == AF_INET6) {
        // Dual-stack: "::" also accepts IPv4 (as ::ffff:a.b.c.d).
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
    }
    if (bind(fd, ai->ai_addr, ai->ai_addrlen) < 0 || listen(fd, backlog) < 0 ||
        link_set_nonblocking(fd) != ERR_OK) {
        int saved_errno = errno;
        close(fd);
        errno = saved_errno;
        return -1;
    }
    return fd;
}

ErrCode hub_open_tcp_listener(const char *host, uint16_t port, int backlog, int *out_fd, uint16_t *out_port) {
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICSERV;
    struct addrinfo *addrs = NULL;
    if (getaddrinfo(host, port_text, &hints, &addrs) != 0 || addrs == NULL) {
        LOG_ERROR("cannot resolve listen address '%s'", host);
        return ERR_CONFIG;
    }
    int fd = -1;
    int last_errno = 0;
    for (const struct addrinfo *ai = addrs; ai != NULL && fd < 0; ai = ai->ai_next) {
        fd = hub_listen_on(ai, backlog);
        last_errno = (fd < 0) ? errno : 0;
    }
    freeaddrinfo(addrs);
    struct sockaddr_storage bound = {0};
    socklen_t bound_len = sizeof(bound);
    if (fd >= 0 && getsockname(fd, (struct sockaddr *)&bound, &bound_len) < 0) {
        last_errno = errno;
        close(fd);
        fd = -1;
    }
    if (fd < 0) {
        LOG_ERROR("could not listen on %s port %u (errno %d)", host, (unsigned)port, last_errno);
        return (last_errno == EADDRINUSE) ? ERR_ADDRESS_IN_USE : ERR_NET;
    }
    *out_fd = fd;
    *out_port = hub_sockaddr_port(&bound);
    return ERR_OK;
}

// The chat listener. Every interface by default: "::" with IPv6 dual-stack
// (a host without IPv6 falls back to 0.0.0.0). --local binds 127.0.0.1 and,
// best effort, ::1 on the same port (a v6 loopback socket never accepts v4).
static ErrCode hub_open_listener(Hub *hub) {
    const char *host = hub->config.bind_host;
    bool is_default = host == NULL || host[0] == '\0';
    if (is_default && hub->config.is_loopback_only) {
        ErrCode err = hub_open_tcp_listener("127.0.0.1", hub->config.port, HUB_LISTEN_BACKLOG, &hub->listen_fd,
                                            &hub->port);
        uint16_t v6_port = 0;
        if (err == ERR_OK &&
            hub_open_tcp_listener("::1", hub->port, HUB_LISTEN_BACKLOG, &hub->listen_fd_v6, &v6_port) != ERR_OK) {
            hub->listen_fd_v6 = -1;
            LOG_WARN("could not also listen on [::1]:%u; IPv4 loopback only", (unsigned)hub->port);
        }
        return err;
    }
    if (is_default) {
        host = "::";
    }
    ErrCode err = hub_open_tcp_listener(host, hub->config.port, HUB_LISTEN_BACKLOG, &hub->listen_fd, &hub->port);
    if (err != ERR_OK && err != ERR_ADDRESS_IN_USE && is_default) {
        LOG_WARN("IPv6 unavailable; listening on 0.0.0.0 only");
        err = hub_open_tcp_listener("0.0.0.0", hub->config.port, HUB_LISTEN_BACKLOG, &hub->listen_fd, &hub->port);
    }
    return err;
}

static ErrCode hub_open_wake_pipe(Hub *hub) {
    int fds[2] = {-1, -1};
    if (pipe(fds) < 0) {
        return ERR_IO;
    }
    hub->wake_read_fd = fds[0];
    hub->wake_write_fd = fds[1];
    if (link_set_nonblocking(fds[0]) != ERR_OK || link_set_nonblocking(fds[1]) != ERR_OK) {
        return ERR_IO;
    }
    return ERR_OK;
}

static void hub_add_user_stored_bytes(Hub *hub, uint64_t user_id, uint64_t bytes) {
    int32_t idx = hub_find_user_by_id(hub, user_id);
    if (idx < 0) {
        return;
    }
    HubUser *user = &hub->users[idx];
    if (bytes > UINT64_MAX - user->stored_bytes) {
        user->stored_bytes = UINT64_MAX;
    } else {
        user->stored_bytes += bytes;
    }
}

static void hub_on_seg_boot_record(uint64_t author_id, uint64_t record_bytes, void *userdata) {
    hub_add_user_stored_bytes(userdata, author_id, record_bytes);
}

static void hub_on_blob_boot_bytes(uint64_t user_id, uint64_t total_bytes, void *userdata) {
    hub_add_user_stored_bytes(userdata, user_id, total_bytes);
}

typedef struct {
    Hub *hub;
    uint64_t last_id;
    ErrCode err;
} LegacyMigrateCtx;

static bool hub_migrate_legacy_row(const SdbMessage *row, void *userdata) {
    LegacyMigrateCtx *ctx = userdata;
    ctx->last_id = row->id;
    bool is_valid = row->has_attachment ? proto_caption_is_valid(row->body)
                                        : proto_text_is_valid(row->body);
    if (!is_valid || row->author_id == 0) {
        return true;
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
    size_t encoded_len = 0;
    ctx->err = proto_packet_encode(&p, ctx->hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &encoded_len);
    if (ctx->err == ERR_OK) {
        ctx->err = seglog_append(ctx->hub->seglog, row->channel_id, row->id, row->author_id,
                                 row->sent_at_ms, (uint8_t)PACKET_MESSAGE, PROTO_FLAG_NONE,
                                 bytes_make(ctx->hub->fanout_buf, encoded_len));
    }
    if (ctx->err == ERR_OK) {
        hub_add_user_stored_bytes(ctx->hub, row->author_id, seglog_record_size(encoded_len));
    }
    return ctx->err == ERR_OK;
}

static ErrCode hub_migrate_legacy_messages(Hub *hub) {
    for (uint32_t i = 0; i < hub->channel_count; i++) {
        uint64_t ch_id = hub->channels[i].id;
        LegacyMigrateCtx ctx = {.hub = hub, .last_id = 0u, .err = ERR_OK};
        for (;;) {
            uint64_t prev = ctx.last_id;
            ErrCode err = sdb_visit_messages_after(hub->db, ch_id, prev, 1024u,
                                                   hub_migrate_legacy_row, &ctx);
            if (err != ERR_OK) {
                return err;
            }
            if (ctx.err != ERR_OK) {
                return ctx.err;
            }
            if (ctx.last_id == prev) {
                break;
            }
        }
    }
    return ERR_OK;
}

static ErrCode hub_open_segments(Hub *hub) {
    char derived_dir[1024];
    const char *seg_dir = hub->config.seg_dir;
    if (seg_dir == NULL || seg_dir[0] == '\0') {
        int n = (hub->config.db_path[0] != ':')
                    ? snprintf(derived_dir, sizeof(derived_dir), "%s-segments", hub->config.db_path)
                    : snprintf(derived_dir, sizeof(derived_dir), "%s/segments", hub->config.blob_dir);
        if (n <= 0 || (size_t)n >= sizeof(derived_dir)) {
            return ERR_BUFFER_TOO_SMALL;
        }
        seg_dir = derived_dir;
    }
    snprintf(hub->seg_dir, sizeof(hub->seg_dir), "%s", seg_dir);
    SegLogConfig scfg = {
        .dir = seg_dir,
        .max_segment_bytes = hub->config.max_segment_bytes,
        .sync_on_append = false,
    };
    ErrCode err = seglog_open(&scfg, hub_on_seg_boot_record, hub, &hub->seglog);
    if (err == ERR_OK) {
        err = sdb_load_user_blob_bytes(hub->db, hub_on_blob_boot_bytes, hub);
    }
    uint64_t legacy_max_id = 0;
    if (err == ERR_OK) {
        err = sdb_max_message_id(hub->db, &legacy_max_id);
    }
    if (err == ERR_OK && seglog_total_records(hub->seglog) == 0u && legacy_max_id > 0u) {
        err = hub_migrate_legacy_messages(hub);
    }
    if (err == ERR_OK) {
        hub->boot_segment_records = seglog_total_records(hub->seglog);
        uint64_t seg_max = seglog_max_message_id(hub->seglog);
        hub->next_message_id = (seg_max > legacy_max_id) ? seg_max : legacy_max_id;
        LOG_INFO("segment log: %llu records (%llu bytes, max_id %llu, recovered %u tails)",
                 (unsigned long long)seglog_total_records(hub->seglog),
                 (unsigned long long)seglog_total_bytes(hub->seglog),
                 (unsigned long long)hub->next_message_id,
                 (unsigned)seglog_recovered_truncations(hub->seglog));
    }
    return err;
}

ErrCode hub_create(const HubConfig *config, Hub **out_hub) {
    if (config == NULL || out_hub == NULL || config->db_path == NULL || config->blob_dir == NULL ||
        config->live.user_rate.burst == 0 || config->live.user_rate.per_second == 0) {
        return ERR_INVALID_ARG;
    }
    Hub *hub = calloc(1, sizeof(*hub));
    if (hub == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    hub->config = *config;
    if (hub->config.live.register_rate.burst == 0 || hub->config.live.register_rate.per_second == 0) {
        hub->config.live.register_rate = (RateLimit){.burst = HUB_REGISTER_BURST, .per_second = HUB_REGISTER_PER_SECOND};
    }
    if (hub->config.user_byte_quota == 0) {
        hub->config.user_byte_quota = HUB_DEFAULT_USER_BYTE_QUOTA;
    }
    hub->listen_fd = -1;
    hub->listen_fd_v6 = -1;
    hub->admin_fd = -1;
    hub->udp_fd = -1;
    hub->wake_read_fd = -1;
    hub->wake_write_fd = -1;
    hub_fed_init(hub);  // Before any failure path: hub_destroy closes its fds.
    atomic_init(&hub->should_stop, false);
    atomic_init(&hub->should_reload, false);
    rate_bucket_init(&hub->register_bucket, &hub->config.live.register_rate, link_now_ms());
    // Fixed tables: pages are only committed as rows are actually used.
    hub->users = calloc(HUB_MAX_USERS, sizeof(HubUser));
    hub->channels = calloc(HUB_MAX_CHANNELS, sizeof(HubChannel));
    hub->emotes = calloc(EMOTE_MAX_COUNT, sizeof(HubEmote));
    hub->calls = calloc(HUB_MAX_CALLS, sizeof(HubCall));
    hub->fanout_buf = malloc(PROTO_MAX_PACKET_BYTES);
    hub->scratch_blob_buf = malloc(PROTO_MAX_BOOKMARK_BLOB_BYTES);
    hub->scratch_ct_buf = malloc(PROTO_MAX_E2EE_BYTES);
    hub->user_groups = calloc(HUB_MAX_USER_GROUPS, sizeof(HubUserGroup));
    bool is_allocated = hub->users != NULL && hub->channels != NULL && hub->emotes != NULL &&
                        hub->calls != NULL && hub->fanout_buf != NULL &&
                        hub->scratch_blob_buf != NULL && hub->scratch_ct_buf != NULL && hub->user_groups != NULL;
    ErrCode err = is_allocated ? ERR_OK : ERR_OUT_OF_MEMORY;
    if (err == ERR_OK) {
        err = hub_ops_init(hub);  // Workspace name, TLS: fail before any I/O.
    }
    if (err == ERR_OK) {
        err = sdb_open(config->db_path, &hub->db);
    }
    if (err == ERR_OK) {
        err = hub_load_state(hub);
    }
    if (err == ERR_OK) {
        err = hub_fed_prepare(hub);  // Shared channels exist before anyone joins.
    }
    if (err == ERR_OK) {
        err = blob_store_open(config->blob_dir, &hub->blobs);
    }
    if (err == ERR_OK) {
        err = hub_open_segments(hub);
    }
    if (err == ERR_OK) {
        err = hub_open_wake_pipe(hub);
    }
    if (err == ERR_OK) {
        err = hub_worker_start(hub->wake_write_fd, &hub->worker);
    }
    if (err == ERR_OK) {
        err = hub_open_listener(hub);
    }
    if (err == ERR_OK) {
        err = hub_admin_open(hub);
    }
    if (err == ERR_OK) {
        err = hub_call_open_udp(hub);
    }
    if (err == ERR_OK) {
        hub_scheduled_refresh_next(hub);
    }
    if (err != ERR_OK) {
        hub_destroy(&hub);
        return err;
    }
    *out_hub = hub;
    return ERR_OK;
}

uint16_t hub_port(const Hub *hub) {
    return hub->port;
}

uint16_t hub_udp_port(const Hub *hub) {
    return hub->udp_port;
}

bool hub_listener_has_nodelay(const Hub *hub) {
    return hub != NULL && link_socket_has_nodelay(hub->listen_fd);
}

void hub_request_stop(Hub *hub) {
    // Only an atomic store and write(2): both async-signal-safe.
    atomic_store(&hub->should_stop, true);
    uint8_t byte = 1;
    ssize_t ignored = write(hub->wake_write_fd, &byte, 1);
    (void)ignored;
}

static void hub_close_fd(int *fd) {
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

void hub_destroy(Hub **hub_ptr) {
    if (hub_ptr == NULL || *hub_ptr == NULL) {
        return;
    }
    Hub *hub = *hub_ptr;
    hub_worker_stop(&hub->worker);  // Before anything a result could touch.
    for (uint32_t i = 0; i < hub->conn_count; i++) {
        link_destroy(&hub->conns[i]->link);
        hub_conn_release_transfers(hub, hub->conns[i]);
        free(hub->conns[i]);
        hub->conns[i] = NULL;
    }
    hub->conn_count = 0;
    hub_close_fd(&hub->listen_fd);
    hub_close_fd(&hub->listen_fd_v6);
    hub_fed_shutdown(hub);
    hub_admin_close(hub);
    tls_context_destroy(&hub->tls_ctx);
    hub_close_fd(&hub->udp_fd);
    hub_close_fd(&hub->wake_read_fd);
    hub_close_fd(&hub->wake_write_fd);
    hub_call_cleanup_all(hub);
    free(hub->calls);
    hub->calls = NULL;
    seglog_close(&hub->seglog);
    free(hub->fanout_buf);
    hub->fanout_buf = NULL;
    free(hub->scratch_blob_buf);
    hub->scratch_blob_buf = NULL;
    free(hub->scratch_ct_buf);
    hub->scratch_ct_buf = NULL;
    sdb_close(&hub->db);
    blob_store_close(&hub->blobs);
    hub_account_free(hub);
    free(hub->users);
    hub->users = NULL;
    free(hub->channels);
    hub->channels = NULL;
    free(hub->emotes);
    hub->emotes = NULL;
    crypto_wipe(&hub->identity, sizeof(hub->identity));
    crypto_wipe(hub->token_key, sizeof(hub->token_key));
    free(hub);
    *hub_ptr = NULL;
}
