#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub/hub_ctx.h"
#include "features/productivity/productivity_api.h"
#include "enterprise/fed_api.h"
#include "enterprise/fed_internal.h"
#include "hub/hub_routes.h"
#include "platform/plat_net.h"
#include "net/fed.h"
#include "net/tls.h"
#include "storage/segment_log.h"
#include "features/channels/db_channels.h"

#define HUB_FED_REDIAL_MS 3000

#define HUB_FED_NO_PEER   HUB_MAX_FED_PEERS

static const char FED_CHANNEL_DOMAIN[] = "clack-fed-channel-v1";

void hub_fed_init(Hub *hub) {
    uint64_t start = (uint64_t)hub_wall_clock_ms() * 1000u;
    for (uint32_t i = 0; i < HUB_MAX_FED_PEERS; i++) {
        hub->fed.links[i] = (HubFedLink){.dial_fd = -1, .channel_index = -1, .tx_seq = start};
    }
}

void hub_fed_shutdown(Hub *hub) {
    for (uint32_t i = 0; i < HUB_MAX_FED_PEERS; i++) {
        plat_socket_close(hub->fed.links[i].dial_fd);
        hub->fed.links[i].dial_fd = -1;
        hub->fed.links[i].conn = NULL;
        tls_context_destroy(&hub->fed.links[i].tls_client_ctx);
    }
}

int32_t hub_fed_find_channel(const Hub *hub, uint32_t peer_index, uint64_t crypto_id) {
    const HubFedLink *link = &hub->fed.links[peer_index];
    for (uint32_t i = 0; i < link->channel_count; i++) {
        if (link->crypto_ids[i] == crypto_id) {
            return link->channel_indexes[i];
        }
    }
    return -1;
}

bool hub_fed_is_linked(const Hub *hub, uint32_t index) {
    return hub != NULL && index < hub->config.fed_peer_count && hub->fed.links[index].conn != NULL &&
           hub->fed.links[index].has_hello_in && hub->fed.links[index].has_hello_out;
}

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

static ErrCode hub_fed_prepare_one_channel(Hub *hub, uint32_t peer_index, StrSlice name, bool is_primary) {
    const HubFedPeer *peer = &hub->config.fed_peers[peer_index];
    HubFedLink *link = &hub->fed.links[peer_index];
    if (!proto_channel_name_is_valid(name)) {
        return ERR_INVALID_ARG;
    }
    if (link->channel_count >= HUB_MAX_FED_CHANNELS) {
        return ERR_LIMIT_REACHED;
    }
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
    link->channel_indexes[link->channel_count] = ch;
    link->crypto_ids[link->channel_count] = channel->crypto_id;
    link->channel_count++;
    if (is_primary) {
        link->channel_index = ch;
        link->crypto_id = channel->crypto_id;
    }
    return ERR_OK;
}

static ErrCode hub_fed_prepare_channel(Hub *hub, uint32_t peer_index) {
    const HubFedPeer *peer = &hub->config.fed_peers[peer_index];
    ErrCode err = hub_fed_prepare_one_channel(hub, peer_index, str_from_cstr(peer->channel), true);
    if (err != ERR_OK) {
        return err;
    }
    for (uint32_t k = 0; k < peer->extra_channel_count; k++) {
        err = hub_fed_prepare_one_channel(hub, peer_index, str_from_cstr(peer->extra_channels[k]), false);
        if (err != ERR_OK) {
            return err;
        }
    }
    if (peer->use_tls) {
        const char *ca = (peer->tls_ca_file[0] != '\0') ? peer->tls_ca_file : NULL;
        err = tls_client_context_create(ca, &hub->fed.links[peer_index].tls_client_ctx);
        if (err != ERR_OK) {
            return err;
        }
    }
    return ERR_OK;
}

static bool hub_fed_peer_is_valid(const HubFedPeer *peer) {
    if (!proto_peer_label_is_valid(str_from_cstr(peer->label)) ||
        !proto_channel_name_is_valid(str_from_cstr(peer->channel)) ||
        peer->extra_channel_count >= HUB_MAX_FED_CHANNELS) {
        return false;
    }
    for (uint32_t k = 0; k < peer->extra_channel_count; k++) {
        if (!proto_channel_name_is_valid(str_from_cstr(peer->extra_channels[k]))) {
            return false;
        }
    }
    return true;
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

uint32_t hub_fed_peer_by_label(const Hub *hub, StrSlice label) {
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (str_equals(label, str_from_cstr(hub->config.fed_peers[i].label))) {
            return i;
        }
    }
    return HUB_FED_NO_PEER;
}

void hub_fed_send(Hub *hub, uint32_t peer_index, FedEnvelope *env) {
    HubFedLink *link = &hub->fed.links[peer_index];
    if (link->conn == NULL || link->conn->should_close) {
        return;
    }
    static uint8_t wire[PROTO_MAX_FED_BYTES];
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
    hub->fed.links[peer_index].has_hello_out = true;
}

static void hub_fed_on_link_up(Hub *hub, uint32_t peer_index) {
    const HubFedPeer *peer = &hub->config.fed_peers[peer_index];
    HubFedLink *link = &hub->fed.links[peer_index];
    LOG_INFO("federation link to '%s' is up (%u channel(s))", peer->label, link->channel_count);
    for (uint32_t ci = 0; ci < link->channel_count; ci++) {
        int32_t ch = link->channel_indexes[ci];
        if (ch < 0) {
            continue;
        }
        FedEnvelope sync = {0};
        sync.type = FED_CHANNEL_SYNC;
        sync.body.channel_sync.crypto_id = link->crypto_ids[ci];
        sync.body.channel_sync.channel_name = str_make(hub->channels[ch].name, hub->channels[ch].name_len);
        sync.body.channel_sync.history_scope = peer->history_scope;
        sync.body.channel_sync.history_since_ms = peer->history_since_ms;
        hub_fed_send(hub, peer_index, &sync);
        for (uint32_t u = 0; u < hub->user_count; u++) {
            if (!hub->users[u].is_remote && hub_is_member(hub, (int32_t)u, ch)) {
                hub_fed_send_user(hub, peer_index, (int32_t)u);
                hub_fed_send_member_ch(hub, peer_index, link->crypto_ids[ci], (int32_t)u, true);
            }
        }
    }
}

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

ErrCode hub_fed_on_hello(Hub *hub, HubConn *conn, uint32_t peer_index, const FedEnvelope *env) {
    const HubFedPeer *peer = &hub->config.fed_peers[peer_index];
    if (!str_equals(env->body.hello.label, str_from_cstr(peer->label)) ||
        !str_equals(env->body.hello.channel_name, str_from_cstr(peer->channel))) {
        LOG_WARN("federation: '%s' names another label or channel; refusing the link", peer->label);
        return ERR_FORBIDDEN;
    }
    HubFedLink *link = &hub->fed.links[peer_index];
    if (link->conn != NULL && link->conn != conn) {
        bool keep_existing = link->has_hello_out && !link->has_hello_in &&
                             memcmp(hub->identity.public_key, peer->identity, FED_HUB_KEY_BYTES) < 0;
        if (keep_existing) {
            return ERR_PEER_CLOSED;
        }
        hub_close_conn_later(link->conn, ERR_PEER_CLOSED);
        link->has_hello_out = false;
    }
    link->conn = conn;
    conn->is_fed = true;
    conn->fed_peer = peer_index;
    conn->auth_deadline_ms = INT64_MAX;
    link->has_hello_in = true;
    if (!link->has_hello_out) {
        hub_fed_send_hello(hub, peer_index);
    }
    hub_fed_on_link_up(hub, peer_index);
    return ERR_OK;
}

ErrCode hub_fed_on_packet(Hub *hub, HubConn *conn, const Packet *packet) {
    bool could_be_link = conn->is_fed || (conn->user_index < 0 && !conn->is_data && !conn->is_auth_pending &&
                                          !conn->is_totp_pending);
    uint32_t peer_index = hub_fed_claimed_peer(hub, packet->data.fed.envelope);
    if (!could_be_link || peer_index == HUB_FED_NO_PEER || (conn->is_fed && conn->fed_peer != peer_index)) {
        return ERR_MALFORMED_PACKET;
    }
    FedEnvelope env;
    ErrCode err = fed_envelope_open(packet->data.fed.envelope, hub->config.fed_peers[peer_index].identity,
                                    hub->identity.public_key, hub->fed.links[peer_index].rx_seq, hub_wall_clock_ms(), &env);
    if (err != ERR_OK) {
        LOG_WARN("federation: refused an envelope from '%s': %s", hub->config.fed_peers[peer_index].label,
                 err_str(err));
        return err;
    }
    hub->fed.links[peer_index].rx_seq = env.seq;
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
    HubFedLink *link = &hub->fed.links[conn->fed_peer];
    if (link->conn == conn) {
        link->conn = NULL;
        link->has_hello_in = false;
        link->has_hello_out = false;
        link->next_dial_ms = link_now_ms() + HUB_FED_REDIAL_MS;
        LOG_INFO("federation link to '%s' is down", hub->config.fed_peers[conn->fed_peer].label);
    }
}

static int hub_fed_dial(const HubFedPeer *peer) {
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)peer->port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICSERV;
    struct addrinfo *addrs = NULL;
    if (getaddrinfo(peer->host, port_text, &hints, &addrs) != 0 || addrs == NULL) {
        LOG_WARN("federation: could not resolve peer host '%s'", peer->host);
        return -1;
    }
    int fd = plat_socket(addrs->ai_family, addrs->ai_socktype, addrs->ai_protocol);
    bool is_started = fd >= 0 && link_configure_socket(fd) == ERR_OK &&
                      (plat_connect(fd, addrs->ai_addr, (socklen_t)addrs->ai_addrlen) == 0 || errno == EINPROGRESS);
    freeaddrinfo(addrs);
    if (!is_started && fd >= 0) {
        plat_socket_close(fd);
        fd = -1;
    }
    return fd;
}

static bool hub_fed_wants_dial(const Hub *hub, uint32_t i) {
    return hub->config.fed_peers[i].host[0] != '\0' && hub->fed.links[i].conn == NULL && hub->fed.links[i].dial_fd < 0;
}

void hub_fed_tick(Hub *hub, int64_t now_ms) {
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (hub_fed_wants_dial(hub, i) && now_ms >= hub->fed.links[i].next_dial_ms) {
            hub->fed.links[i].next_dial_ms = now_ms + HUB_FED_REDIAL_MS;
            hub->fed.links[i].dial_fd = hub_fed_dial(&hub->config.fed_peers[i]);
        }
    }
}

int64_t hub_fed_next_deadline(const Hub *hub) {
    int64_t due = INT64_MAX;
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (hub_fed_wants_dial(hub, i) && hub->fed.links[i].next_dial_ms < due) {
            due = hub->fed.links[i].next_dial_ms;
        }
    }
    return due;
}

size_t hub_fed_poll_fds(const Hub *hub, PlatPollFd *fds) {
    size_t count = 0;
    for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
        if (hub->fed.links[i].dial_fd >= 0) {
            fds[count++] = plat_pollfd(hub->fed.links[i].dial_fd, POLLOUT);
        }
    }
    return count;
}

static void hub_fed_open_link(Hub *hub, uint32_t peer_index, int fd) {
    HubConn *conn = (hub->conn_count < HUB_MAX_CONNS) ? calloc(1, sizeof(*conn)) : NULL;
    if (conn == NULL) {
        plat_socket_close(fd);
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
    hub_route_init_conn(conn, now);
    conn->auth_deadline_ms = now + LINK_HANDSHAKE_TIMEOUT_MS;
    if (link_create(fd, CRYPTO_ROLE_CLIENT, PROTO_DIR_TO_CLIENT, &hub->identity, HUB_TX_BUFFER_BYTES, now,
                    &conn->link) != ERR_OK) {
        plat_socket_close(fd);
        free(conn);
        return;
    }
    if (hub->fed.links[peer_index].tls_client_ctx != NULL) {
        TlsConn *tls = NULL;
        ErrCode err = tls_conn_create(hub->fed.links[peer_index].tls_client_ctx, fd, false,
                                      hub->config.fed_peers[peer_index].host, &tls);
        if (err == ERR_OK) {
            err = link_attach_tls(conn->link, &tls);
        }
        tls_conn_destroy(&tls);
        if (err != ERR_OK) {
            link_destroy(&conn->link);
            free(conn);
            return;
        }
    }
    hub->fed.links[peer_index].conn = conn;
    hub->fed.links[peer_index].has_hello_in = false;
    hub->fed.links[peer_index].has_hello_out = false;
    hub->conns[hub->conn_count++] = conn;
}

static void hub_fed_finish_dial(Hub *hub, uint32_t peer_index) {
    int fd = hub->fed.links[peer_index].dial_fd;
    hub->fed.links[peer_index].dial_fd = -1;
    int so_error = 0;
    if (!plat_getsockopt_int(fd, SOL_SOCKET, SO_ERROR, &so_error) || so_error != 0) {
        plat_socket_close(fd);
        return;
    }
    hub_fed_open_link(hub, peer_index, fd);
}

void hub_fed_on_poll(Hub *hub, const PlatPollFd *fds, size_t count) {
    for (size_t k = 0; k < count; k++) {
        if ((fds[k].revents & (POLLOUT | POLLERR | POLLHUP)) == 0) {
            continue;
        }
        for (uint32_t i = 0; i < hub->config.fed_peer_count; i++) {
            if (plat_pollfd_is(&fds[k], hub->fed.links[i].dial_fd)) {
                hub_fed_finish_dial(hub, i);
            }
        }
    }
}
