// Integration test: two real transports on localhost exchange 1,000 rapid
// messages in each direction over the encrypted protocol, plus hostile-peer
// scenarios driven from a raw TCP socket.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "net/transport.h"
#include "test_util.h"

#define MESSAGE_COUNT 1000u
#define WAIT_TIMEOUT_MS 15000

typedef struct {
    Transport *transport;
    uint16_t listen_port;
    bool is_secured;
    bool has_peer_name;
    char peer_name[PROTO_MAX_NAME_BYTES + 1];
    char safety_code[CRYPTO_SAFETY_CODE_CHARS];
    uint32_t received;
    bool is_order_ok;
    uint32_t send_failures;
    uint32_t disconnects;
    ErrCode last_disconnect_reason;
} Peer;

static int64_t now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(long ms) {
    struct timespec ts = {.tv_sec = 0, .tv_nsec = ms * 1000000L};
    nanosleep(&ts, NULL);
}

static void peer_handle_text(Peer *peer, const NetEvent *evt) {
    char expected[32];
    snprintf(expected, sizeof(expected), "message #%u", (unsigned)peer->received);
    bool is_match = evt->data.text_received.msg_id == peer->received &&
                    strcmp(evt->data.text_received.text, expected) == 0;
    if (!is_match) {
        peer->is_order_ok = false;
    }
    peer->received++;
}

static void peer_pump(Peer *peer) {
    NetEvent evt = {0};
    while (transport_poll_event(peer->transport, &evt)) {
        switch (evt.type) {
        case NET_EVT_LISTENING:
            peer->listen_port = evt.data.listening.port;
            break;
        case NET_EVT_SECURED:
            peer->is_secured = true;
            memcpy(peer->safety_code, evt.data.secured.safety_code, sizeof(peer->safety_code));
            break;
        case NET_EVT_PEER_NAME:
            peer->has_peer_name = true;
            memcpy(peer->peer_name, evt.data.peer_name.name, sizeof(peer->peer_name));
            break;
        case NET_EVT_TEXT_RECEIVED:
            peer_handle_text(peer, &evt);
            break;
        case NET_EVT_SEND_FAILED:
            peer->send_failures++;
            break;
        case NET_EVT_DISCONNECTED:
            peer->disconnects++;
            peer->last_disconnect_reason = evt.data.disconnected.reason;
            break;
        case NET_EVT_ERROR:
            break;
        }
        net_event_release(&evt);
    }
}

typedef bool (*Condition)(const Peer *a, const Peer *b);

static bool wait_until(Peer *a, Peer *b, Condition cond) {
    int64_t deadline = now_ms() + WAIT_TIMEOUT_MS;
    while (now_ms() < deadline) {
        peer_pump(a);
        if (b != NULL) {
            peer_pump(b);
        }
        if (cond(a, b)) {
            return true;
        }
        sleep_ms(2);
    }
    return false;
}

static bool cond_listening(const Peer *a, const Peer *b) { (void)b; return a->listen_port != 0; }
static bool cond_both_named(const Peer *a, const Peer *b) { return a->has_peer_name && b->has_peer_name; }
static bool cond_all_received(const Peer *a, const Peer *b) {
    return a->received == MESSAGE_COUNT && b->received == MESSAGE_COUNT;
}
static bool cond_disconnected(const Peer *a, const Peer *b) { (void)b; return a->disconnects > 0; }

static void send_with_retry(Peer *self, uint32_t index) {
    char text[32];
    snprintf(text, sizeof(text), "message #%u", (unsigned)index);
    NetCommand cmd = {0};
    CHECK(net_command_make_send_text(index, 1765000000000 + index, str_from_cstr(text), &cmd) == ERR_OK);
    // A full command queue is back-pressure, not an error: retry.
    while (transport_send(self->transport, &cmd) == ERR_QUEUE_FULL) {
        peer_pump(self);
        sleep_ms(1);
    }
}

static Peer peer_start(const char *name) {
    Peer peer = {0};
    peer.is_order_ok = true;
    CHECK(transport_start(str_from_cstr(name), NULL, NULL, &peer.transport) == ERR_OK);
    return peer;
}

static void peer_listen(Peer *peer) {
    NetCommand cmd = {0};
    cmd.type = NET_CMD_LISTEN;
    cmd.data.listen.port = 0;
    CHECK(transport_send(peer->transport, &cmd) == ERR_OK);
    CHECK(wait_until(peer, NULL, cond_listening));
}

static void test_thousand_messages_each_way(void) {
    Peer alice = peer_start("alice");
    Peer bob = peer_start("bob");
    peer_listen(&alice);

    NetCommand connect = {0};
    connect.type = NET_CMD_CONNECT;
    snprintf(connect.data.connect.host, sizeof(connect.data.connect.host), "127.0.0.1");
    connect.data.connect.port = alice.listen_port;
    CHECK(transport_send(bob.transport, &connect) == ERR_OK);

    CHECK(wait_until(&alice, &bob, cond_both_named));
    CHECK(alice.is_secured && bob.is_secured);
    CHECK(strcmp(alice.peer_name, "bob") == 0 && strcmp(bob.peer_name, "alice") == 0);
    CHECK(strcmp(alice.safety_code, bob.safety_code) == 0);

    int64_t start = now_ms();
    for (uint32_t i = 0; i < MESSAGE_COUNT; i++) {
        send_with_retry(&alice, i);
        send_with_retry(&bob, i);
    }
    CHECK(wait_until(&alice, &bob, cond_all_received));
    fprintf(stderr, "    %u messages each way delivered in %lld ms\n", (unsigned)MESSAGE_COUNT,
            (long long)(now_ms() - start));
    CHECK(alice.received == MESSAGE_COUNT && bob.received == MESSAGE_COUNT);
    CHECK(alice.is_order_ok && bob.is_order_ok);
    CHECK(alice.send_failures == 0 && bob.send_failures == 0);

    transport_stop(&bob.transport);
    CHECK(wait_until(&alice, NULL, cond_disconnected));
    CHECK(alice.last_disconnect_reason == ERR_PEER_CLOSED);
    transport_stop(&alice.transport);
    CHECK(alice.transport == NULL);
}

// Opens a raw TCP socket to the listener and writes attacker-chosen bytes.
static int raw_connect(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void hostile_peer_case(Peer *victim, const uint8_t *bytes, size_t len, ErrCode expected) {
    victim->disconnects = 0;
    int fd = raw_connect(victim->listen_port);
    CHECK(fd >= 0);
    CHECK(send(fd, bytes, len, 0) == (ssize_t)len);
    CHECK(wait_until(victim, NULL, cond_disconnected));
    CHECK(victim->last_disconnect_reason == expected);
    close(fd);
}

static void test_hostile_peers_are_dropped(void) {
    Peer victim = peer_start("victim");
    peer_listen(&victim);

    // 4 GiB length prefix: rejected from the header alone, nothing allocated.
    const uint8_t huge[] = {0xFF, 0xFF, 0xFF, 0xFF, 'A', 'A'};
    hostile_peer_case(&victim, huge, sizeof(huge), ERR_FRAME_TOO_LARGE);

    const uint8_t empty[] = {0, 0, 0, 0};
    hostile_peer_case(&victim, empty, sizeof(empty), ERR_FRAME_EMPTY);

    uint8_t bad_hello[4 + PROTO_HELLO_BYTES] = {0, 0, 0, PROTO_HELLO_BYTES, 'H', 'T', 'T', 'P'};
    hostile_peer_case(&victim, bad_hello, sizeof(bad_hello), ERR_MALFORMED_PACKET);

    // Valid framing, valid magic, but an all-zero (low-order) X25519 key.
    uint8_t weak_key[4 + PROTO_HELLO_BYTES] = {0, 0, 0, PROTO_HELLO_BYTES, 'C', 'L', 'K', '1', 1};
    hostile_peer_case(&victim, weak_key, sizeof(weak_key), ERR_CRYPTO);

    // After all that abuse an honest peer can still connect.
    Peer honest = peer_start("honest");
    NetCommand connect = {0};
    connect.type = NET_CMD_CONNECT;
    snprintf(connect.data.connect.host, sizeof(connect.data.connect.host), "127.0.0.1");
    connect.data.connect.port = victim.listen_port;
    CHECK(transport_send(honest.transport, &connect) == ERR_OK);
    CHECK(wait_until(&victim, &honest, cond_both_named));

    transport_stop(&honest.transport);
    transport_stop(&victim.transport);
}

static void test_send_without_peer_reports_failure(void) {
    Peer lonely = peer_start("lonely");
    send_with_retry(&lonely, 7);
    int64_t deadline = now_ms() + WAIT_TIMEOUT_MS;
    while (lonely.send_failures == 0 && now_ms() < deadline) {
        peer_pump(&lonely);
        sleep_ms(2);
    }
    CHECK(lonely.send_failures == 1);
    transport_stop(&lonely.transport);
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_thousand_messages_each_way);
    RUN_TEST(test_hostile_peers_are_dropped);
    RUN_TEST(test_send_without_peer_reports_failure);
    return test_finish("p2p");
}
