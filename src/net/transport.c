#include "net/transport.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "core/log.h"
#include "core/queue.h"

_Static_assert(PROTO_KEY_BYTES == CRYPTO_PUBLIC_KEY_BYTES, "protocol/crypto key size mismatch");

#define COMMAND_QUEUE_CAPACITY 1024u
#define EVENT_QUEUE_CAPACITY   4096u
#define RECONNECT_DELAY_MS     2000
#define HANDSHAKE_TIMEOUT_MS   10000
#define EVENT_PUSH_WAIT_MS     100u
#define POLL_MAX_WAIT_MS       1000
#define RX_BUFFER_BYTES        (PROTO_FRAME_HEADER_BYTES + PROTO_MAX_FRAME_BYTES)
#define TX_BUFFER_BYTES        (256u * 1024u)
// Worst-case bytes one outgoing encrypted packet occupies in the TX buffer.
#define MAX_WIRE_PACKET_BYTES  (PROTO_FRAME_HEADER_BYTES + PROTO_MAX_PACKET_BYTES + CRYPTO_STREAM_ABYTES)

#if defined(MSG_NOSIGNAL)
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0  // macOS: SIGPIPE is suppressed per socket via SO_NOSIGPIPE.
#endif

typedef enum {
    LINK_IDLE,
    LINK_TCP_CONNECTING,       // Non-blocking connect() in flight.
    LINK_AWAIT_HELLO,          // Our HELLO is queued; waiting for the peer's.
    LINK_AWAIT_STREAM_HEADER,  // Keys derived; waiting for the peer's stream header.
    LINK_SECURE,               // Encrypted packets flow both ways.
} LinkState;

struct Transport {
    // --- Shared between threads (thread-safe members only) ---
    Queue *commands;
    Queue *events;
    int wake_read_fd;   // Self-pipe: written by transport_send to interrupt poll().
    int wake_write_fd;
    atomic_bool should_stop;
    pthread_t thread;
    bool has_thread;
    NetWakeFn wake_fn;
    void *wake_userdata;
    char local_name[PROTO_MAX_NAME_BYTES + 1];
    size_t local_name_len;

    // --- Owned exclusively by the network thread ---
    int listen_fd;
    int peer_fd;
    LinkState link;
    CryptoRole role;
    CryptoSession *crypto;
    int64_t handshake_deadline_ms;
    bool should_reconnect;
    char remote_host[NET_MAX_HOST_BYTES + 1];
    uint16_t remote_port;
    int64_t next_connect_ms;
    size_t rx_len;
    size_t tx_len;
    uint8_t rx[RX_BUFFER_BYTES];
    uint8_t tx[TX_BUFFER_BYTES];
    uint8_t plain[PROTO_MAX_FRAME_BYTES];
};

// ===========================================================================
// Small utilities
// ===========================================================================

static int64_t net_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static void net_close_fd(int *fd) {
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

static ErrCode net_set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return ERR_IO;
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        return ERR_IO;
    }
    return ERR_OK;
}

static ErrCode net_configure_socket(int fd) {
    if (net_set_nonblocking(fd) != ERR_OK) {
        return ERR_IO;
    }
    int one = 1;
    // Chat messages are small: send immediately instead of batching (Nagle).
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#if defined(SO_NOSIGPIPE)
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    return ERR_OK;
}

// ===========================================================================
// Command / event ownership helpers
// ===========================================================================

ErrCode net_command_make_send_text(uint64_t msg_id, int64_t sent_at_ms, StrSlice text,
                                   NetCommand *out_cmd) {
    if (out_cmd == NULL || !proto_text_is_valid(text)) {
        return ERR_INVALID_ARG;
    }
    char *copy = malloc(text.len + 1);
    if (copy == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, text.ptr, text.len);
    copy[text.len] = '\0';

    NetCommand cmd = {0};
    cmd.type = NET_CMD_SEND_TEXT;
    cmd.data.send_text.msg_id = msg_id;
    cmd.data.send_text.sent_at_ms = sent_at_ms;
    cmd.data.send_text.text = copy;
    cmd.data.send_text.text_len = text.len;
    *out_cmd = cmd;
    return ERR_OK;
}

void net_command_release(NetCommand *cmd) {
    if (cmd == NULL) {
        return;
    }
    if (cmd->type == NET_CMD_SEND_TEXT) {
        free(cmd->data.send_text.text);
        cmd->data.send_text.text = NULL;
        cmd->data.send_text.text_len = 0;
    }
}

void net_event_release(NetEvent *evt) {
    if (evt == NULL) {
        return;
    }
    if (evt->type == NET_EVT_TEXT_RECEIVED) {
        free(evt->data.text_received.text);
        evt->data.text_received.text = NULL;
        evt->data.text_received.text_len = 0;
    }
}

// Hands an event to the UI thread. Blocks (in short slices) while the event
// queue is full so that no message is ever dropped; gives up only on shutdown.
static void net_emit(Transport *t, NetEvent *evt) {
    while (!atomic_load(&t->should_stop)) {
        ErrCode err = queue_push_wait(t->events, evt, EVENT_PUSH_WAIT_MS);
        if (err == ERR_OK) {
            if (t->wake_fn != NULL) {
                t->wake_fn(t->wake_userdata);
            }
            return;
        }
    }
    net_event_release(evt);
}

static void net_emit_simple(Transport *t, NetEventType type, ErrCode code) {
    NetEvent evt = {0};
    evt.type = type;
    if (type == NET_EVT_DISCONNECTED) {
        evt.data.disconnected.reason = code;
    } else if (type == NET_EVT_ERROR) {
        evt.data.error.code = code;
    }
    net_emit(t, &evt);
}

// ===========================================================================
// Link lifecycle
// ===========================================================================

static void link_close(Transport *t, ErrCode reason) {
    if (t->link == LINK_IDLE) {
        return;
    }
    bool was_connected = (t->link != LINK_TCP_CONNECTING);
    net_close_fd(&t->peer_fd);
    crypto_session_destroy(&t->crypto);
    t->link = LINK_IDLE;
    t->rx_len = 0;
    t->tx_len = 0;
    if (t->should_reconnect) {
        t->next_connect_ms = net_now_ms() + RECONNECT_DELAY_MS;
    }
    if (was_connected) {
        LOG_INFO("peer link closed: %s", err_str(reason));
        net_emit_simple(t, NET_EVT_DISCONNECTED, reason);
    }
}

// Appends one frame (header + payload) to the TX buffer.
static ErrCode link_queue_frame(Transport *t, const uint8_t *payload, size_t len) {
    if (len > TX_BUFFER_BYTES - PROTO_FRAME_HEADER_BYTES ||
        t->tx_len > TX_BUFFER_BYTES - PROTO_FRAME_HEADER_BYTES - len) {
        return ERR_BUFFER_TOO_SMALL;
    }
    ErrCode err = proto_frame_write_header(len, &t->tx[t->tx_len]);
    if (err != ERR_OK) {
        return err;
    }
    memcpy(&t->tx[t->tx_len + PROTO_FRAME_HEADER_BYTES], payload, len);
    t->tx_len += PROTO_FRAME_HEADER_BYTES + len;
    return ERR_OK;
}

static ErrCode link_queue_packet(Transport *t, const Packet *packet) {
    uint8_t encoded[PROTO_MAX_PACKET_BYTES];
    size_t encoded_len = 0;
    ErrCode err = proto_packet_encode(packet, encoded, sizeof(encoded), &encoded_len);
    if (err != ERR_OK) {
        return err;
    }
    size_t cipher_len = 0;
    err = crypto_session_encrypt(t->crypto, bytes_make(encoded, encoded_len), t->plain,
                                 sizeof(t->plain), &cipher_len);
    if (err != ERR_OK) {
        return err;
    }
    return link_queue_frame(t, t->plain, cipher_len);
}

// TCP is up (either side): start the handshake by sending our HELLO.
static ErrCode link_begin_handshake(Transport *t, CryptoRole role) {
    t->role = role;
    t->rx_len = 0;
    t->tx_len = 0;
    ErrCode err = crypto_session_create(role, &t->crypto);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t key[CRYPTO_PUBLIC_KEY_BYTES];
    crypto_session_public_key(t->crypto, key);
    uint8_t hello[PROTO_HELLO_BYTES];
    size_t hello_len = 0;
    err = proto_hello_encode(key, hello, sizeof(hello), &hello_len);
    if (err != ERR_OK) {
        return err;
    }
    t->link = LINK_AWAIT_HELLO;
    t->handshake_deadline_ms = net_now_ms() + HANDSHAKE_TIMEOUT_MS;
    return link_queue_frame(t, hello, hello_len);
}

// ===========================================================================
// Inbound frame handling (one function per handshake stage)
// ===========================================================================

static ErrCode on_hello_frame(Transport *t, ByteSlice payload) {
    uint8_t peer_key[PROTO_KEY_BYTES];
    ErrCode err = proto_hello_decode(payload, peer_key);
    if (err != ERR_OK) {
        return err;
    }
    uint8_t header[CRYPTO_STREAM_HEADER_BYTES];
    err = crypto_session_derive(t->crypto, peer_key, header);
    if (err != ERR_OK) {
        return err;
    }
    t->link = LINK_AWAIT_STREAM_HEADER;
    return link_queue_frame(t, header, sizeof(header));
}

static ErrCode on_stream_header_frame(Transport *t, ByteSlice payload) {
    if (payload.len != CRYPTO_STREAM_HEADER_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    ErrCode err = crypto_session_accept_header(t->crypto, payload.ptr);
    if (err != ERR_OK) {
        return err;
    }
    t->link = LINK_SECURE;

    NetEvent evt = {0};
    evt.type = NET_EVT_SECURED;
    crypto_session_safety_code(t->crypto, evt.data.secured.safety_code);
    net_emit(t, &evt);

    Packet ident = {0};
    ident.type = PACKET_IDENT;
    ident.data.ident.name = str_make(t->local_name, t->local_name_len);
    return link_queue_packet(t, &ident);
}

static ErrCode on_packet(Transport *t, const Packet *packet) {
    NetEvent evt = {0};
    switch (packet->type) {
    case PACKET_IDENT: {
        StrSlice name = packet->data.ident.name;
        evt.type = NET_EVT_PEER_NAME;
        memcpy(evt.data.peer_name.name, name.ptr, name.len);  // len <= PROTO_MAX_NAME_BYTES
        evt.data.peer_name.name[name.len] = '\0';
        break;
    }
    case PACKET_TEXT: {
        StrSlice text = packet->data.text.text;
        char *copy = malloc(text.len + 1);
        if (copy == NULL) {
            return ERR_OUT_OF_MEMORY;
        }
        memcpy(copy, text.ptr, text.len);
        copy[text.len] = '\0';
        evt.type = NET_EVT_TEXT_RECEIVED;
        evt.data.text_received.msg_id = packet->data.text.msg_id;
        evt.data.text_received.sent_at_ms = packet->data.text.sent_at_ms;
        evt.data.text_received.text = copy;
        evt.data.text_received.text_len = text.len;
        break;
    }
    }
    net_emit(t, &evt);
    return ERR_OK;
}

static ErrCode on_secure_frame(Transport *t, ByteSlice payload) {
    size_t plain_len = 0;
    ErrCode err = crypto_session_decrypt(t->crypto, payload, t->plain, sizeof(t->plain), &plain_len);
    if (err != ERR_OK) {
        return err;
    }
    Packet packet = {0};
    err = proto_packet_decode(bytes_make(t->plain, plain_len), &packet);
    if (err != ERR_OK) {
        return err;
    }
    return on_packet(t, &packet);
}

static ErrCode on_frame(Transport *t, ByteSlice payload) {
    switch (t->link) {
    case LINK_AWAIT_HELLO:         return on_hello_frame(t, payload);
    case LINK_AWAIT_STREAM_HEADER: return on_stream_header_frame(t, payload);
    case LINK_SECURE:              return on_secure_frame(t, payload);
    case LINK_IDLE:
    case LINK_TCP_CONNECTING:      return ERR_NOT_CONNECTED;
    }
    return ERR_NOT_CONNECTED;
}

// ===========================================================================
// Socket I/O
// ===========================================================================

// Extracts and handles every complete frame currently in the RX buffer.
static ErrCode link_process_rx(Transport *t) {
    size_t offset = 0;
    ErrCode err = ERR_OK;
    while (err == ERR_OK) {
        ByteSlice payload = {0};
        size_t consumed = 0;
        err = proto_frame_parse(bytes_make(&t->rx[offset], t->rx_len - offset), &payload, &consumed);
        if (err != ERR_OK || consumed == 0) {
            break;
        }
        err = on_frame(t, payload);
        offset += consumed;
    }
    if (err == ERR_OK && offset > 0) {
        memmove(t->rx, &t->rx[offset], t->rx_len - offset);
        t->rx_len -= offset;
    }
    return err;
}

static ErrCode link_read(Transport *t) {
    // RX capacity equals the largest legal frame, so a full buffer can only
    // happen with a complete frame inside it, which link_process_rx consumes.
    size_t room = sizeof(t->rx) - t->rx_len;
    ssize_t n = recv(t->peer_fd, &t->rx[t->rx_len], room, 0);
    if (n == 0) {
        return ERR_PEER_CLOSED;
    }
    if (n < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? ERR_OK : ERR_NET;
    }
    t->rx_len += (size_t)n;
    return link_process_rx(t);
}

static ErrCode link_flush(Transport *t) {
    size_t sent_total = 0;
    while (sent_total < t->tx_len) {
        ssize_t n = send(t->peer_fd, &t->tx[sent_total], t->tx_len - sent_total, SEND_FLAGS);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                break;
            }
            return ERR_NET;
        }
        sent_total += (size_t)n;
    }
    memmove(t->tx, &t->tx[sent_total], t->tx_len - sent_total);
    t->tx_len -= sent_total;
    return ERR_OK;
}

static void link_finish_connect(Transport *t) {
    int so_error = 0;
    socklen_t len = sizeof(so_error);
    if (getsockopt(t->peer_fd, SOL_SOCKET, SO_ERROR, &so_error, &len) < 0 || so_error != 0) {
        LOG_DEBUG("connect attempt failed (errno %d); will retry", so_error);
        link_close(t, ERR_NET);
        return;
    }
    LOG_INFO("TCP connected to %s:%u", t->remote_host, (unsigned)t->remote_port);
    ErrCode err = link_begin_handshake(t, CRYPTO_ROLE_CLIENT);
    if (err != ERR_OK) {
        link_close(t, err);
    }
}

// Resolves the host (IPv4) and starts a non-blocking connect.
static void link_start_connect(Transport *t) {
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)t->remote_port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *addrs = NULL;
    t->next_connect_ms = net_now_ms() + RECONNECT_DELAY_MS;
    if (getaddrinfo(t->remote_host, port_text, &hints, &addrs) != 0 || addrs == NULL) {
        LOG_WARN("could not resolve host '%s'", t->remote_host);
        return;
    }
    int fd = socket(addrs->ai_family, addrs->ai_socktype, addrs->ai_protocol);
    if (fd < 0 || net_configure_socket(fd) != ERR_OK) {
        net_close_fd(&fd);
        goto cleanup;
    }
    int rc = connect(fd, addrs->ai_addr, addrs->ai_addrlen);
    if (rc < 0 && errno != EINPROGRESS) {
        LOG_DEBUG("connect failed immediately (errno %d)", errno);
        net_close_fd(&fd);
        goto cleanup;
    }
    t->peer_fd = fd;
    t->link = LINK_TCP_CONNECTING;

cleanup:
    freeaddrinfo(addrs);
}

static void listener_accept(Transport *t) {
    int fd = accept(t->listen_fd, NULL, NULL);
    if (fd < 0) {
        return;
    }
    // Part 1 is strictly 1-to-1: refuse extra peers instead of queueing them.
    if (t->link != LINK_IDLE) {
        LOG_WARN("rejected an extra incoming connection (already have a peer)");
        close(fd);
        return;
    }
    if (net_configure_socket(fd) != ERR_OK) {
        close(fd);
        return;
    }
    LOG_INFO("accepted incoming peer connection");
    t->peer_fd = fd;
    ErrCode err = link_begin_handshake(t, CRYPTO_ROLE_SERVER);
    if (err != ERR_OK) {
        link_close(t, err);
    }
}

static ErrCode listener_open(Transport *t, uint16_t port, uint16_t *out_port) {
    net_close_fd(&t->listen_fd);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return ERR_NET;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    socklen_t addr_len = sizeof(addr);
    if (bind(fd, (struct sockaddr *)&addr, addr_len) < 0 || listen(fd, 4) < 0 ||
        net_set_nonblocking(fd) != ERR_OK ||
        getsockname(fd, (struct sockaddr *)&addr, &addr_len) < 0) {
        int saved_errno = errno;
        LOG_ERROR("could not listen on port %u (errno %d)", (unsigned)port, saved_errno);
        close(fd);
        // On macOS, AirPlay Receiver holds ports 5000 and 7000 by default.
        return (saved_errno == EADDRINUSE) ? ERR_ADDRESS_IN_USE : ERR_NET;
    }
    t->listen_fd = fd;
    *out_port = ntohs(addr.sin_port);
    return ERR_OK;
}

// ===========================================================================
// Commands from the UI thread
// ===========================================================================

static void command_send_text(Transport *t, NetCommand *cmd) {
    ErrCode err = ERR_NOT_CONNECTED;
    if (t->link == LINK_SECURE) {
        Packet packet = {0};
        packet.type = PACKET_TEXT;
        packet.data.text.msg_id = cmd->data.send_text.msg_id;
        packet.data.text.sent_at_ms = cmd->data.send_text.sent_at_ms;
        packet.data.text.text = str_make(cmd->data.send_text.text, cmd->data.send_text.text_len);
        err = link_queue_packet(t, &packet);
    }
    if (err != ERR_OK) {
        NetEvent evt = {0};
        evt.type = NET_EVT_SEND_FAILED;
        evt.data.send_failed.msg_id = cmd->data.send_text.msg_id;
        evt.data.send_failed.reason = err;
        net_emit(t, &evt);
    }
}

static void command_handle(Transport *t, NetCommand *cmd) {
    switch (cmd->type) {
    case NET_CMD_LISTEN: {
        uint16_t bound_port = 0;
        ErrCode err = listener_open(t, cmd->data.listen.port, &bound_port);
        if (err != ERR_OK) {
            net_emit_simple(t, NET_EVT_ERROR, err);
            break;
        }
        LOG_INFO("listening on port %u", (unsigned)bound_port);
        NetEvent evt = {0};
        evt.type = NET_EVT_LISTENING;
        evt.data.listening.port = bound_port;
        net_emit(t, &evt);
        break;
    }
    case NET_CMD_CONNECT:
        memcpy(t->remote_host, cmd->data.connect.host, sizeof(t->remote_host));
        t->remote_host[NET_MAX_HOST_BYTES] = '\0';
        t->remote_port = cmd->data.connect.port;
        t->should_reconnect = true;
        t->next_connect_ms = net_now_ms();
        break;
    case NET_CMD_SEND_TEXT:
        command_send_text(t, cmd);
        break;
    case NET_CMD_DISCONNECT:
        t->should_reconnect = false;
        link_close(t, ERR_OK);
        break;
    }
    net_command_release(cmd);
}

// Pulls commands only while the TX buffer can absorb a worst-case packet.
// This bounds memory and naturally applies back-pressure to the UI.
static void commands_drain(Transport *t) {
    while (TX_BUFFER_BYTES - t->tx_len >= MAX_WIRE_PACKET_BYTES) {
        NetCommand cmd = {0};
        if (queue_try_pop(t->commands, &cmd) != ERR_OK) {
            return;
        }
        command_handle(t, &cmd);
    }
}

// ===========================================================================
// Thread main loop
// ===========================================================================

static int loop_poll_timeout(const Transport *t) {
    int64_t now = net_now_ms();
    int64_t wait = POLL_MAX_WAIT_MS;
    if (t->link == LINK_IDLE && t->should_reconnect) {
        wait = t->next_connect_ms - now;
    } else if (t->link == LINK_AWAIT_HELLO || t->link == LINK_AWAIT_STREAM_HEADER) {
        wait = t->handshake_deadline_ms - now;
    }
    if (wait < 0) {
        wait = 0;
    }
    return (wait > POLL_MAX_WAIT_MS) ? POLL_MAX_WAIT_MS : (int)wait;
}

static void loop_handle_peer(Transport *t, short revents) {
    if (t->link == LINK_TCP_CONNECTING) {
        if ((revents & (POLLOUT | POLLERR | POLLHUP)) != 0) {
            link_finish_connect(t);
        }
        return;
    }
    ErrCode err = ERR_OK;
    if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        err = link_read(t);
    }
    if (err == ERR_OK && t->tx_len > 0) {
        err = link_flush(t);
    }
    if (err != ERR_OK) {
        link_close(t, err);
    }
}

static void loop_handle_timers(Transport *t) {
    int64_t now = net_now_ms();
    bool is_handshaking = (t->link == LINK_AWAIT_HELLO || t->link == LINK_AWAIT_STREAM_HEADER);
    if (is_handshaking && now >= t->handshake_deadline_ms) {
        link_close(t, ERR_TIMEOUT);
    }
    if (t->link == LINK_IDLE && t->should_reconnect && now >= t->next_connect_ms) {
        link_start_connect(t);
    }
}

static void loop_drain_wake_pipe(Transport *t) {
    uint8_t sink[64];
    while (read(t->wake_read_fd, sink, sizeof(sink)) > 0) {
        // Keep draining; the bytes carry no data.
    }
}

static void loop_iterate(Transport *t) {
    struct pollfd fds[3] = {0};
    nfds_t count = 0;
    fds[count++] = (struct pollfd){.fd = t->wake_read_fd, .events = POLLIN};
    nfds_t listen_index = count;
    if (t->listen_fd >= 0) {
        fds[count++] = (struct pollfd){.fd = t->listen_fd, .events = POLLIN};
    }
    nfds_t peer_index = count;
    if (t->peer_fd >= 0) {
        bool is_connecting = (t->link == LINK_TCP_CONNECTING);
        short events = is_connecting ? POLLOUT : POLLIN;
        if (!is_connecting && t->tx_len > 0) {
            events |= POLLOUT;
        }
        fds[count++] = (struct pollfd){.fd = t->peer_fd, .events = events};
    }
    if (poll(fds, count, loop_poll_timeout(t)) < 0 && errno != EINTR) {
        LOG_ERROR("poll failed (errno %d)", errno);
        return;
    }
    if ((fds[0].revents & POLLIN) != 0) {
        loop_drain_wake_pipe(t);
    }
    if (t->listen_fd >= 0 && listen_index < count && (fds[listen_index].revents & POLLIN) != 0) {
        listener_accept(t);
    }
    if (peer_index < count && fds[peer_index].fd == t->peer_fd && fds[peer_index].revents != 0) {
        loop_handle_peer(t, fds[peer_index].revents);
    }
    commands_drain(t);
    // Flush right away so freshly queued messages do not wait for POLLOUT.
    if (t->peer_fd >= 0 && t->link != LINK_TCP_CONNECTING && t->tx_len > 0) {
        ErrCode err = link_flush(t);
        if (err != ERR_OK) {
            link_close(t, err);
        }
    }
    loop_handle_timers(t);
}

static void *net_thread_main(void *arg) {
    Transport *t = arg;
    while (!atomic_load(&t->should_stop)) {
        loop_iterate(t);
    }
    link_close(t, ERR_OK);
    net_close_fd(&t->listen_fd);
    return NULL;
}

// ===========================================================================
// Public API (UI thread)
// ===========================================================================

static void transport_wake(Transport *t) {
    uint8_t byte = 1;
    // A full pipe already guarantees a pending wake-up, so EAGAIN is fine.
    ssize_t ignored = write(t->wake_write_fd, &byte, 1);
    (void)ignored;
}

static ErrCode transport_open_wake_pipe(Transport *t) {
    int fds[2] = {-1, -1};
    if (pipe(fds) < 0) {
        return ERR_IO;
    }
    t->wake_read_fd = fds[0];
    t->wake_write_fd = fds[1];
    if (net_set_nonblocking(fds[0]) != ERR_OK || net_set_nonblocking(fds[1]) != ERR_OK) {
        return ERR_IO;
    }
    return ERR_OK;
}

static void transport_free(Transport *t) {
    NetCommand cmd = {0};
    while (t->commands != NULL && queue_try_pop(t->commands, &cmd) == ERR_OK) {
        net_command_release(&cmd);
    }
    NetEvent evt = {0};
    while (t->events != NULL && queue_try_pop(t->events, &evt) == ERR_OK) {
        net_event_release(&evt);
    }
    queue_destroy(&t->commands);
    queue_destroy(&t->events);
    net_close_fd(&t->wake_read_fd);
    net_close_fd(&t->wake_write_fd);
    net_close_fd(&t->listen_fd);
    net_close_fd(&t->peer_fd);
    crypto_session_destroy(&t->crypto);
    free(t);
}

ErrCode transport_start(StrSlice local_name, NetWakeFn wake_fn, void *wake_userdata,
                        Transport **out_transport) {
    if (out_transport == NULL || !proto_name_is_valid(local_name)) {
        return ERR_INVALID_ARG;
    }
    Transport *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    t->wake_read_fd = -1;
    t->wake_write_fd = -1;
    t->listen_fd = -1;
    t->peer_fd = -1;
    t->wake_fn = wake_fn;
    t->wake_userdata = wake_userdata;
    memcpy(t->local_name, local_name.ptr, local_name.len);
    t->local_name_len = local_name.len;
    atomic_init(&t->should_stop, false);

    ErrCode err = queue_create(COMMAND_QUEUE_CAPACITY, sizeof(NetCommand), &t->commands);
    if (err == ERR_OK) {
        err = queue_create(EVENT_QUEUE_CAPACITY, sizeof(NetEvent), &t->events);
    }
    if (err == ERR_OK) {
        err = transport_open_wake_pipe(t);
    }
    if (err == ERR_OK && pthread_create(&t->thread, NULL, net_thread_main, t) != 0) {
        err = ERR_THREAD;
    }
    if (err != ERR_OK) {
        transport_free(t);
        return err;
    }
    t->has_thread = true;
    *out_transport = t;
    return ERR_OK;
}

void transport_stop(Transport **transport) {
    if (transport == NULL || *transport == NULL) {
        return;
    }
    Transport *t = *transport;
    atomic_store(&t->should_stop, true);
    transport_wake(t);
    if (t->has_thread) {
        pthread_join(t->thread, NULL);
    }
    transport_free(t);
    *transport = NULL;
}

ErrCode transport_send(Transport *transport, NetCommand *cmd) {
    if (transport == NULL || cmd == NULL) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = queue_try_push(transport->commands, cmd);
    if (err != ERR_OK) {
        return err;
    }
    memset(cmd, 0, sizeof(*cmd));
    transport_wake(transport);
    return ERR_OK;
}

bool transport_poll_event(Transport *transport, NetEvent *out_event) {
    if (transport == NULL || out_event == NULL) {
        return false;
    }
    return queue_try_pop(transport->events, out_event) == ERR_OK;
}
