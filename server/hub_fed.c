// Part 16: hub-to-hub federation (shared channels, "Slack Connect").
//
// Each configured peer is another hub whose identity key our operator
// pinned. One side dials (the peer has a host), the other accepts on its
// normal port; both run the usual signed handshake, so the link is
// encrypted and the dialer has already checked the peer's identity. Then
// both send a signed FED_HELLO naming the channel they share; from there on
// every envelope is signed, addressed to us, and in sequence (net/fed.c).
//
// What crosses the link: the people in the shared channel (name, the id
// E2EE binds, their public identity bundle), their membership, top-level
// posts and Sender Keys. Message bodies and keys are end-to-end ciphertext
// the hubs cannot read; members bind the channel's crypto_id and everyone's
// global id, so the same ciphertext verifies on both hubs.
//
// A remote person gets a local row named "name@label" with no password
// (such a name can never sign in: it is not a valid user name).

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub_internal.h"
#include "net/fed.h"
#include "segment_log.h"

#define HUB_FED_REDIAL_MS 3000
#define HUB_FED_NO_PEER   HUB_MAX_FED_PEERS

static const char FED_CHANNEL_DOMAIN[] = "clack-fed-channel-v1";

// ===========================================================================
// State
// ===========================================================================

void hub_fed_init(Hub *hub) {
    // Sequence numbers start at the boot time in microseconds, so they keep
    // increasing across restarts (the peer remembers the last one it saw).
    uint64_t start = (uint64_t)hub_wall_clock_ms() * 1000u;
    for (uint32_t i = 0; i < HUB_MAX_FED_PEERS; i++) {
        hub->fed[i] = (HubFedLink){.dial_fd = -1, .channel_index = -1, .tx_seq = start};
    }
}

void hub_fed_shutdown(Hub *hub) {
    for (uint32_t i = 0; i < HUB_MAX_FED_PEERS; i++) {
        if (hub->fed[i].dial_fd >= 0) {
            close(hub->fed[i].dial_fd);
            hub->fed[i].dial_fd = -1;
        }
        hub->fed[i].conn = NULL;  // hub_destroy frees the connections.
    }
}

bool hub_fed_is_linked(const Hub *hub, uint32_t index) {
    return hub != NULL && index < hub->config.fed_peer_count && hub->fed[index].conn != NULL &&
           hub->fed[index].has_hello_in && hub->fed[index].has_hello_out;
}

// Both hubs derive the same id from the two keys (in byte order) and the name.
static uint64_t hub_fed_crypto_id(const uint8_t a[32], const uint8_t b[32], StrSlice name) {
    uint8_t input[sizeof(FED_CHANNEL_DOMAIN) - 1u + 64u + PROTO_MAX_NAME_BYTES];
    size_t len = sizeof(FED_CHANNEL_DOMAIN) - 1u;
    memcpy(input, FED_CHANNEL_DOMAIN, len);
    bool is_a_first = memcmp(a, b, 32) < 0;
    memcpy(input + len, is_a_first ? a : b, 32);
    memcpy(input + len + 32u, is_a_first ? b : a, 32);
    len += 64u;
    memcpy(input + len, name.ptr, name.len);
    len += name.len;
    uint8_t digest[CRYPTO_SHA256_BYTES];
    crypto_sha256(bytes_make(input, len), digest);
    uint64_t id = 0;
    for (size_t i = 0; i < 8u; i++) {
        id = (id << 8) | digest[i];
    }
    id &= 0x7FFFFFFFFFFFFFFFull;
    return (id == 0) ? 1u : id;
}

// The shared channel exists from startup (public, owned by the hub), so
// local members can join before the link first comes up.
static ErrCode hub_fed_prepare_channel(Hub *hub, uint32_t peer_index) {
    const HubFedPeer *peer = &hub->config.fed_peers[peer_index];
    StrSlice name = str_from_cstr(peer->channel);
    int32_t ch = hub_find_channel_by_name(hub, name);
    if (ch < 0) {
        uint64_t id = 0;
        int64_t now_ms = hub_wall_clock_ms();
        ErrCode err = sdb_insert_channel(hub->db, name, 0, (uint8_t)PROTO_VISIBILITY_PUBLIC, now_ms, &id);
        if (err == ERR_OK) {
            err = hub_append_channel(hub, id, name, &ch);
        }
        if (err != ERR_OK) {
            return err;
        }
        hub->channels[ch].visibility = PROTO_VISIBILITY_PUBLIC;
        hub->channels[ch].created_at_ms = now_ms;
    }
    HubChannel *channel = &hub->channels[ch];
    channel->is_shared = true;
    channel->fed_peer = peer_index;
    channel->crypto_id = hub_fed_crypto_id(hub->identity.public_key, peer->identity, name);
    hub->fed[peer_index].channel_index = ch;
    hub->fed[peer_index].crypto_id = channel->crypto_id;
    return ERR_OK;
}

static bool hub_fed_peer_is_valid(const HubFedPeer *peer) {
    return proto_peer_label_is_valid(str_from_cstr(peer->label)) &&
           proto_channel_name_is_valid(str_from_cstr(peer->channel));
}

ErrCode hub_fed_prepare(Hub *hub) {
    if (hub->config.fed_peer_count > HUB_MAX_FED_PEERS ||
        (hub->config.fed_peer_count > 0 && !proto_peer_label_is_valid(str_from_cstr(hub->config.fed_label)))) {
        return ERR_INVALID_ARG;
    }
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (!hub_fed_peer_is_valid(&hub->config.fed_peers[i])) {
            return ERR_INVALID_ARG;
        }
        ErrCode err = hub_fed_prepare_channel(hub, i);
        if (err != ERR_OK) {
            return err;
        }
    }
    return ERR_OK;
}

// ===========================================================================
// Remote people
// ===========================================================================

static uint32_t hub_fed_peer_by_label(const Hub *hub, StrSlice label) {
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (str_equals(label, str_from_cstr(hub->config.fed_peers[i].label))) {
            return i;
        }
    }
    return HUB_FED_NO_PEER;
}

ErrCode hub_append_remote_user(Hub *hub, uint64_t id, StrSlice name, uint64_t global_id, int32_t *out_index) {
    if (hub->user_count >= HUB_MAX_USERS) {
        return ERR_LIMIT_REACHED;
    }
    bool is_sorted = hub->user_count == 0 || hub->users[hub->user_count - 1].id < id;
    if (id == 0 || global_id == 0 || !is_sorted || !proto_remote_user_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    const char *at = memchr(name.ptr, '@', name.len);
    size_t label_at = (size_t)(at - name.ptr) + 1u;
    HubUser *user = &hub->users[hub->user_count];
    memset(user, 0, sizeof(*user));
    user->id = id;
    memcpy(user->name, name.ptr, name.len);
    user->name_len = name.len;
    user->is_remote = true;
    user->global_id = global_id;
    user->fed_peer = hub_fed_peer_by_label(hub, str_make(name.ptr + label_at, name.len - label_at));
    rate_bucket_init(&user->bucket, &hub->config.live.user_rate, link_now_ms());
    RateLimit key_rate = {.burst = HUB_SENDER_KEY_BURST, .per_second = HUB_SENDER_KEY_PER_SECOND};
    rate_bucket_init(&user->sender_key_bucket, &key_rate, link_now_ms());
    *out_index = (int32_t)hub->user_count;
    hub->user_count++;
    return ERR_OK;
}

// A remote person of this peer by their global id, or -1.
static int32_t hub_fed_find_remote(const Hub *hub, uint32_t peer_index, uint64_t global_id) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        const HubUser *user = &hub->users[i];
        if (user->is_remote && user->fed_peer == peer_index && user->global_id == global_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static int32_t hub_fed_find_local(const Hub *hub, uint64_t global_id) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (!hub->users[i].is_remote && hub->users[i].global_id == global_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static bool hub_fed_global_id_is_taken(const Hub *hub, uint64_t global_id) {
    for (uint32_t i = 0; i < hub->user_count; i++) {
        if (hub->users[i].global_id == global_id) {
            return true;
        }
    }
    return false;
}

// ===========================================================================
// Sending
// ===========================================================================

static void hub_fed_send(Hub *hub, uint32_t peer_index, FedEnvelope *env) {
    HubFedLink *link = &hub->fed[peer_index];
    if (link->conn == NULL || link->conn->should_close) {
        return;  // Not linked: the peer catches up on membership at the next link-up.
    }
    static uint8_t wire[PROTO_MAX_FED_BYTES];  // Hub thread only.
    size_t len = 0;
    memcpy(env->from_hub, hub->identity.public_key, FED_HUB_KEY_BYTES);
    memcpy(env->to_hub, hub->config.fed_peers[peer_index].identity, FED_HUB_KEY_BYTES);
    env->seq = link->tx_seq + 1u;
    env->sent_at_ms = hub_wall_clock_ms();
    ErrCode err = fed_envelope_seal(env, hub->identity.secret_key, wire, sizeof(wire), &len);
    if (err != ERR_OK) {
        LOG_WARN("federation: could not seal an envelope: %s", err_str(err));
        return;
    }
    link->tx_seq = env->seq;
    Packet p = {0};
    p.type = PACKET_FED;
    p.data.fed.envelope = bytes_make(wire, len);
    hub_send(link->conn, &p);
}

static void hub_fed_send_hello(Hub *hub, uint32_t peer_index) {
    FedEnvelope env = {0};
    env.type = FED_HELLO;
    env.body.hello.label = str_from_cstr(hub->config.fed_label);
    env.body.hello.channel_name = str_from_cstr(hub->config.fed_peers[peer_index].channel);
    hub_fed_send(hub, peer_index, &env);
    hub->fed[peer_index].has_hello_out = true;
}

static void hub_fed_send_user(Hub *hub, uint32_t peer_index, int32_t user_index) {
    const HubUser *user = &hub->users[user_index];
    FedEnvelope env = {0};
    env.type = FED_USER;
    env.body.user.global_id = user->global_id;
    env.body.user.name = str_make(user->name, user->name_len);
    env.body.user.has_e2ee_key = user->has_e2ee_key;
    env.body.user.e2ee_key = user->e2ee_key;
    hub_fed_send(hub, peer_index, &env);
}

static void hub_fed_send_member(Hub *hub, uint32_t peer_index, int32_t user_index, bool is_member) {
    FedEnvelope env = {0};
    env.type = FED_MEMBER;
    env.body.member.crypto_id = hub->fed[peer_index].crypto_id;
    env.body.member.global_id = hub->users[user_index].global_id;
    env.body.member.is_member = is_member;
    hub_fed_send(hub, peer_index, &env);
}

// Link up: the peer learns every local member of the shared channel.
static void hub_fed_on_link_up(Hub *hub, uint32_t peer_index) {
    int32_t ch = hub->fed[peer_index].channel_index;
    LOG_INFO("federation link to '%s' is up", hub->config.fed_peers[peer_index].label);
    for (uint32_t u = 0; u < hub->user_count && ch >= 0; u++) {
        if (!hub->users[u].is_remote && hub_is_member(hub, (int32_t)u, ch)) {
            hub_fed_send_user(hub, peer_index, (int32_t)u);
            hub_fed_send_member(hub, peer_index, (int32_t)u, true);
        }
    }
}

// ===========================================================================
// Hooks from the handlers
// ===========================================================================

void hub_fed_on_member(Hub *hub, int32_t channel_index, int32_t user_index, bool is_member) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer)) {
        return;
    }
    if (is_member) {
        hub_fed_send_user(hub, peer, user_index);
    }
    hub_fed_send_member(hub, peer, user_index, is_member);
}

void hub_fed_on_message(Hub *hub, int32_t channel_index, int32_t author_index, uint64_t message_id,
                        ByteSlice ciphertext) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub_fed_is_linked(hub, peer) || hub->users[author_index].is_remote) {
        return;  // Remote posts never bounce back to their own hub.
    }
    FedEnvelope env = {0};
    env.type = FED_MESSAGE;
    env.body.message.crypto_id = hub->channels[channel_index].crypto_id;
    env.body.message.sender_global_id = hub->users[author_index].global_id;
    env.body.message.relay_id = message_id;
    env.body.message.ciphertext = ciphertext;
    hub_fed_send(hub, peer, &env);
}

void hub_fed_on_sender_key(Hub *hub, int32_t channel_index, int32_t sender_index, int32_t recipient_index,
                           uint32_t epoch, ByteSlice ciphertext) {
    uint32_t peer = hub->channels[channel_index].fed_peer;
    if (!hub->channels[channel_index].is_shared || hub->users[recipient_index].fed_peer != peer ||
        !hub_fed_is_linked(hub, peer)) {
        return;  // A key for a remote person of another hub is dropped.
    }
    FedEnvelope env = {0};
    env.type = FED_SENDER_KEY;
    env.body.sender_key.crypto_id = hub->channels[channel_index].crypto_id;
    env.body.sender_key.sender_global_id = hub->users[sender_index].global_id;
    env.body.sender_key.recipient_global_id = hub->users[recipient_index].global_id;
    env.body.sender_key.epoch = epoch;
    env.body.sender_key.ciphertext = ciphertext;
    hub_fed_send(hub, peer, &env);
}

// ===========================================================================
// Receiving: people and membership
// ===========================================================================

static ErrCode hub_fed_create_remote(Hub *hub, uint32_t peer_index, StrSlice name, uint64_t global_id,
                                     int32_t *out_index) {
    if (hub_fed_global_id_is_taken(hub, global_id)) {
        return ERR_ALREADY_EXISTS;
    }
    uint8_t token_hash[SDB_TOKEN_HASH_BYTES];
    crypto_random_bytes(token_hash, sizeof(token_hash));  // Never issued to anyone.
    uint64_t id = 0;
    ErrCode err = sdb_insert_remote_user(hub->db, name, global_id, token_hash, hub_wall_clock_ms(), &id);
    if (err == ERR_OK) {
        err = hub_append_remote_user(hub, id, name, global_id, out_index);
    }
    if (err == ERR_OK) {
        hub->users[*out_index].fed_peer = peer_index;
        hub_broadcast_user(hub, *out_index);
    }
    return err;
}

static ErrCode hub_fed_update_key(Hub *hub, int32_t user_index, const E2eePublicBundle *bundle) {
    HubUser *user = &hub->users[user_index];
    if (!e2ee_bundle_verify(bundle)) {
        return ERR_MALFORMED_PACKET;
    }
    if (user->has_e2ee_key && memcmp(&user->e2ee_key, bundle, sizeof(*bundle)) == 0) {
        return ERR_OK;
    }
    ErrCode err = sdb_set_user_e2ee_key(hub->db, user->id, bundle);
    if (err != ERR_OK) {
        return err;
    }
    user->has_e2ee_key = true;
    user->e2ee_key = *bundle;
    Packet announced = hub_identity_packet(user);
    hub_broadcast_about(hub, user_index, &announced);
    return ERR_OK;
}

static ErrCode hub_fed_on_user(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    char full[PROTO_MAX_NAME_BYTES + 1];
    int n = snprintf(full, sizeof(full), "%.*s@%s", (int)env->body.user.name.len, env->body.user.name.ptr,
                     hub->config.fed_peers[peer_index].label);
    StrSlice name = str_make(full, (n > 0) ? (size_t)n : 0u);
    if (n <= 0 || (size_t)n >= sizeof(full) || !proto_remote_user_name_is_valid(name)) {
        return ERR_MALFORMED_PACKET;  // Too long once labelled: refused, not truncated.
    }
    int32_t index = hub_find_user_by_name(hub, name);
    ErrCode err = ERR_OK;
    if (index < 0) {
        err = hub_fed_create_remote(hub, peer_index, name, env->body.user.global_id, &index);
    } else if (!hub->users[index].is_remote || hub->users[index].fed_peer != peer_index ||
               hub->users[index].global_id != env->body.user.global_id) {
        return ERR_MALFORMED_PACKET;  // A name cannot move to another identity.
    }
    if (err == ERR_OK && env->body.user.has_e2ee_key) {
        err = hub_fed_update_key(hub, index, &env->body.user.e2ee_key);
    }
    return err;
}

static ErrCode hub_fed_on_member_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub->fed[peer_index].channel_index;
    int32_t user = hub_fed_find_remote(hub, peer_index, env->body.member.global_id);
    if (ch < 0 || env->body.member.crypto_id != hub->fed[peer_index].crypto_id || user < 0) {
        return ERR_MALFORMED_PACKET;
    }
    bool is_member = hub_is_member(hub, user, ch);
    if (env->body.member.is_member && !is_member) {
        return hub_join_member(hub, ch, user);
    }
    if (!env->body.member.is_member && is_member) {
        return hub_remove_member(hub, ch, user, 0);
    }
    return ERR_OK;
}

// ===========================================================================
// Receiving: messages and Sender Keys
// ===========================================================================

// Stores a relayed post like a local one (quota, segment log, metadata)
// and fans it out to the local members.
static ErrCode hub_fed_store_message(Hub *hub, int32_t ch, int32_t author, ByteSlice ciphertext) {
    uint64_t channel_id = hub->channels[ch].id;
    uint64_t message_id = hub->next_message_id + 1u;
    int64_t sent_at = hub_wall_clock_ms();
    Packet msg = {0};
    msg.type = PACKET_E2EE_MESSAGE;
    msg.data.e2ee_message.message_id = message_id;
    msg.data.e2ee_message.channel_id = channel_id;
    msg.data.e2ee_message.author_id = hub->users[author].id;
    msg.data.e2ee_message.sent_at_ms = sent_at;
    msg.data.e2ee_message.msg_kind = PROTO_MSG_POST;
    msg.data.e2ee_message.ciphertext = ciphertext;
    size_t len = 0;
    ErrCode err = proto_packet_encode(&msg, hub->fanout_buf, PROTO_MAX_PACKET_BYTES, &len);
    uint64_t record_bytes = (uint64_t)seglog_record_size(len);
    if (err != ERR_OK || !hub_quota_allows(hub, author, record_bytes)) {
        return ERR_OK;  // Over quota: dropped (the link stays up).
    }
    ByteSlice payload = bytes_make(hub->fanout_buf, len);
    err = seglog_append(hub->seglog, channel_id, message_id, hub->users[author].id, sent_at,
                        (uint8_t)PACKET_E2EE_MESSAGE, (uint8_t)PROTO_FLAG_E2EE, payload);
    SdbMessageMeta meta = {.message_id = message_id, .channel_id = channel_id, .author_id = hub->users[author].id,
                           .msg_kind = (uint8_t)PROTO_MSG_POST};
    if (err == ERR_OK) {
        err = sdb_record_message_meta(hub->db, &meta);
    }
    if (err != ERR_OK) {
        return err;
    }
    hub->next_message_id = message_id;
    hub->users[author].stored_bytes += record_bytes;
    ProtoFrameHeader hdr = {.opcode = (uint8_t)PACKET_E2EE_MESSAGE, .flags = (uint8_t)PROTO_FLAG_E2EE,
                            .channel_id = channel_id, .message_id = message_id};
    hub_fan_out_raw(hub, ch, &hdr, payload);
    return ERR_OK;
}

static ErrCode hub_fed_on_message_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub->fed[peer_index].channel_index;
    int32_t author = hub_fed_find_remote(hub, peer_index, env->body.message.sender_global_id);
    if (ch < 0 || env->body.message.crypto_id != hub->fed[peer_index].crypto_id || author < 0 ||
        !hub_is_member(hub, author, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    if (hub->channels[ch].is_archived ||
        !rate_bucket_take(&hub->users[author].bucket, &hub->config.live.user_rate, link_now_ms())) {
        return ERR_OK;  // Read-only here, or too fast: dropped like a local post would be.
    }
    return hub_fed_store_message(hub, ch, author, env->body.message.ciphertext);
}

static ErrCode hub_fed_on_sender_key_env(Hub *hub, uint32_t peer_index, const FedEnvelope *env) {
    int32_t ch = hub->fed[peer_index].channel_index;
    int32_t sender = hub_fed_find_remote(hub, peer_index, env->body.sender_key.sender_global_id);
    int32_t recipient = hub_fed_find_local(hub, env->body.sender_key.recipient_global_id);
    if (ch < 0 || env->body.sender_key.crypto_id != hub->fed[peer_index].crypto_id || sender < 0 ||
        !hub_is_member(hub, sender, ch)) {
        return ERR_MALFORMED_PACKET;
    }
    if (recipient < 0 || !hub_is_member(hub, recipient, ch)) {
        return ERR_OK;  // They just left: dropped quietly, as for local keys.
    }
    uint64_t channel_id = hub->channels[ch].id;
    ByteSlice ct = env->body.sender_key.ciphertext;
    uint32_t epoch = env->body.sender_key.epoch;
    ErrCode err = sdb_put_sender_key(hub->db, channel_id, hub->users[sender].id, hub->users[recipient].id, epoch,
                                     ct, hub_wall_clock_ms(), HUB_SENDER_KEY_KEEP_EPOCHS);
    if (err != ERR_OK) {
        return err;
    }
    Packet relay = {0};
    relay.type = PACKET_SENDER_KEY;
    relay.data.sender_key.channel_id = channel_id;
    relay.data.sender_key.sender_id = hub->users[sender].id;
    relay.data.sender_key.epoch = epoch;
    relay.data.sender_key.ciphertext = ct;
    hub_send_to_user(hub, recipient, &relay);
    return ERR_OK;
}

// ===========================================================================
// Receiving: the link itself
// ===========================================================================

// Which configured peer an envelope claims to come from (its from-key), so
// exactly one signature check runs per envelope.
static uint32_t hub_fed_claimed_peer(const Hub *hub, ByteSlice wire) {
    if (wire.len < 2u + FED_HUB_KEY_BYTES) {
        return HUB_FED_NO_PEER;
    }
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (crypto_bytes_equal(wire.ptr + 2u, hub->config.fed_peers[i].identity, FED_HUB_KEY_BYTES)) {
            return i;
        }
    }
    return HUB_FED_NO_PEER;
}

// The first HELLO turns a fresh connection into the peer's link.
static ErrCode hub_fed_on_hello(Hub *hub, HubConn *conn, uint32_t peer_index, const FedEnvelope *env) {
    const HubFedPeer *peer = &hub->config.fed_peers[peer_index];
    if (!str_equals(env->body.hello.label, str_from_cstr(peer->label)) ||
        !str_equals(env->body.hello.channel_name, str_from_cstr(peer->channel))) {
        LOG_WARN("federation: '%s' names another label or channel; refusing the link", peer->label);
        return ERR_FORBIDDEN;
    }
    HubFedLink *link = &hub->fed[peer_index];
    if (link->conn != NULL && link->conn != conn) {
        hub_close_conn_later(link->conn, ERR_PEER_CLOSED);  // The newer link wins.
        link->has_hello_out = false;
    }
    link->conn = conn;
    conn->is_fed = true;
    conn->fed_peer = peer_index;
    conn->auth_deadline_ms = INT64_MAX;  // A link never times out like a sign-in.
    link->has_hello_in = true;
    if (!link->has_hello_out) {
        hub_fed_send_hello(hub, peer_index);
    }
    hub_fed_on_link_up(hub, peer_index);
    return ERR_OK;
}

static ErrCode hub_fed_dispatch(Hub *hub, HubConn *conn, uint32_t peer_index, const FedEnvelope *env) {
    if (env->type == FED_HELLO) {
        return hub_fed_on_hello(hub, conn, peer_index, env);
    }
    if (!conn->is_fed || !hub->fed[peer_index].has_hello_in) {
        return ERR_MALFORMED_PACKET;  // HELLO comes first.
    }
    switch (env->type) {
    case FED_USER:       return hub_fed_on_user(hub, peer_index, env);
    case FED_MEMBER:     return hub_fed_on_member_env(hub, peer_index, env);
    case FED_MESSAGE:    return hub_fed_on_message_env(hub, peer_index, env);
    case FED_SENDER_KEY: return hub_fed_on_sender_key_env(hub, peer_index, env);
    case FED_HELLO:      break;
    }
    return ERR_MALFORMED_PACKET;
}

ErrCode hub_fed_on_packet(Hub *hub, HubConn *conn, const Packet *packet) {
    bool could_be_link = conn->is_fed || (conn->user_index < 0 && !conn->is_data && !conn->is_auth_pending &&
                                          !conn->is_totp_pending);
    uint32_t peer_index = hub_fed_claimed_peer(hub, packet->data.fed.envelope);
    if (!could_be_link || peer_index == HUB_FED_NO_PEER || (conn->is_fed && conn->fed_peer != peer_index)) {
        return ERR_MALFORMED_PACKET;  // Users never speak FED; a link speaks for one peer.
    }
    FedEnvelope env;
    ErrCode err = fed_envelope_open(packet->data.fed.envelope, hub->config.fed_peers[peer_index].identity,
                                    hub->identity.public_key, hub->fed[peer_index].rx_seq, hub_wall_clock_ms(), &env);
    if (err != ERR_OK) {
        LOG_WARN("federation: refused an envelope from '%s': %s", hub->config.fed_peers[peer_index].label,
                 err_str(err));
        return err;
    }
    hub->fed[peer_index].rx_seq = env.seq;
    return hub_fed_dispatch(hub, conn, peer_index, &env);
}

ErrCode hub_fed_on_secured(Hub *hub, HubConn *conn, const LinkPeer *peer) {
    const HubFedPeer *config = &hub->config.fed_peers[conn->fed_peer];
    if (!peer->has_identity || !crypto_bytes_equal(peer->identity, config->identity, FED_HUB_KEY_BYTES)) {
        LOG_WARN("federation: '%s' answered with an unexpected identity key", config->label);
        return ERR_IDENTITY_CHANGED;
    }
    hub_fed_send_hello(hub, conn->fed_peer);
    return ERR_OK;
}

void hub_fed_on_conn_close(Hub *hub, const HubConn *conn) {
    HubFedLink *link = &hub->fed[conn->fed_peer];
    if (link->conn == conn) {
        link->conn = NULL;
        link->has_hello_in = false;
        link->has_hello_out = false;
        link->next_dial_ms = link_now_ms() + HUB_FED_REDIAL_MS;
        LOG_INFO("federation link to '%s' is down", hub->config.fed_peers[conn->fed_peer].label);
    }
}

// ===========================================================================
// Dialing
// ===========================================================================

// Numeric addresses only: getaddrinfo never touches DNS here, so the hub
// thread cannot block on a lookup.
static int hub_fed_dial(const HubFedPeer *peer) {
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)peer->port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
    struct addrinfo *addrs = NULL;
    if (getaddrinfo(peer->host, port_text, &hints, &addrs) != 0 || addrs == NULL) {
        LOG_WARN("federation: '%s' is not a numeric address", peer->host);
        return -1;
    }
    int fd = socket(addrs->ai_family, addrs->ai_socktype, addrs->ai_protocol);
    bool is_started = fd >= 0 && link_configure_socket(fd) == ERR_OK &&
                      (connect(fd, addrs->ai_addr, addrs->ai_addrlen) == 0 || errno == EINPROGRESS);
    freeaddrinfo(addrs);
    if (!is_started && fd >= 0) {
        close(fd);
        fd = -1;
    }
    return fd;
}

static bool hub_fed_wants_dial(const Hub *hub, uint32_t i) {
    return hub->config.fed_peers[i].host[0] != '\0' && hub->fed[i].conn == NULL && hub->fed[i].dial_fd < 0;
}

void hub_fed_tick(Hub *hub, int64_t now_ms) {
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (hub_fed_wants_dial(hub, i) && now_ms >= hub->fed[i].next_dial_ms) {
            hub->fed[i].next_dial_ms = now_ms + HUB_FED_REDIAL_MS;
            hub->fed[i].dial_fd = hub_fed_dial(&hub->config.fed_peers[i]);
        }
    }
}

int64_t hub_fed_next_deadline(const Hub *hub) {
    int64_t due = INT64_MAX;
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (hub_fed_wants_dial(hub, i) && hub->fed[i].next_dial_ms < due) {
            due = hub->fed[i].next_dial_ms;
        }
    }
    return due;
}

nfds_t hub_fed_poll_fds(const Hub *hub, struct pollfd *fds) {
    nfds_t count = 0;
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (hub->fed[i].dial_fd >= 0) {
            fds[count++] = (struct pollfd){.fd = hub->fed[i].dial_fd, .events = POLLOUT};
        }
    }
    return count;
}

// A finished connect becomes a connection like an accepted one, but we
// are the client of its handshake (and sign our side of it too).
static void hub_fed_open_link(Hub *hub, uint32_t peer_index, int fd) {
    HubConn *conn = (hub->conn_count < HUB_MAX_CONNS) ? calloc(1, sizeof(*conn)) : NULL;
    if (conn == NULL) {
        close(fd);
        return;
    }
    int64_t now = link_now_ms();
    conn->serial = ++hub->next_conn_serial;
    conn->user_index = -1;
    conn->totp_user_index = -1;
    conn->download_fd = -1;
    conn->is_fed = true;
    conn->fed_peer = peer_index;
    hub_productivity_init_conn(conn, now);
    conn->auth_deadline_ms = now + LINK_HANDSHAKE_TIMEOUT_MS;  // Until their HELLO.
    if (link_create(fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, &hub->identity, HUB_TX_BUFFER_BYTES, now,
                    &conn->link) != ERR_OK) {
        close(fd);
        free(conn);
        return;
    }
    hub->fed[peer_index].conn = conn;
    hub->fed[peer_index].has_hello_in = false;
    hub->fed[peer_index].has_hello_out = false;
    hub->conns[hub->conn_count++] = conn;
}

static void hub_fed_finish_dial(Hub *hub, uint32_t peer_index) {
    int fd = hub->fed[peer_index].dial_fd;
    hub->fed[peer_index].dial_fd = -1;
    int so_error = 0;
    socklen_t len = sizeof(so_error);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) < 0 || so_error != 0) {
        close(fd);  // Retried at next_dial_ms.
        return;
    }
    hub_fed_open_link(hub, peer_index, fd);
}

void hub_fed_on_poll(Hub *hub, const struct pollfd *fds, nfds_t count) {
    for (nfds_t k = 0; k < count; k++) {
        if ((fds[k].revents & (POLLOUT | POLLERR | POLLHUP)) == 0) {
            continue;
        }
        for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
            if (hub->fed[i].dial_fd == fds[k].fd) {
                hub_fed_finish_dial(hub, i);
            }
        }
    }
}
