#include <string.h>
#include <time.h>

#include "platform/plat_net.h"
#include "platform/plat_poller.h"
#include "platform/plat_pollset.h"
#include "test_util.h"

typedef struct {
    int client;
    int server;
} SockPair;

static int listen_loopback(uint16_t *out_port) {
    int fd = plat_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = (socklen_t)sizeof(addr);
    plat_socket_set_listen_reuse(fd);
    if (fd < 0 || plat_bind(fd, (struct sockaddr *)&addr, len) != 0 || plat_listen(fd, 64) != 0 ||
        plat_getsockname(fd, (struct sockaddr *)&addr, &len) != 0) {
        plat_socket_close(fd);
        return -1;
    }
    *out_port = ntohs(addr.sin_port);
    return fd;
}

static bool pair_open(SockPair *out) {
    uint16_t port = 0;
    int listener = listen_loopback(&port);
    if (listener < 0) {
        return false;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    out->client = plat_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    bool is_connected = out->client >= 0 &&
                        plat_connect(out->client, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) == 0;
    out->server = is_connected ? plat_accept(listener, NULL, NULL) : -1;
    plat_socket_close(listener);
    if (out->server < 0) {
        plat_socket_close(out->client);
        return false;
    }
    plat_socket_set_nonblocking(out->client);
    plat_socket_set_nonblocking(out->server);
    return true;
}

static void pair_close(SockPair *pair) {
    plat_socket_close(pair->client);
    plat_socket_close(pair->server);
    pair->client = -1;
    pair->server = -1;
}

static uint32_t events_for(PlatPoller *poller, int fd, int timeout_ms) {
    PlatPollerEvent events[32];
    size_t n = 0;
    if (plat_poller_wait(poller, timeout_ms, events, 32, &n) != ERR_OK) {
        return 0xFFFFFFFFu;
    }
    uint32_t seen = 0;
    for (size_t i = 0; i < n; i++) {
        if (events[i].fd == fd) {
            seen |= events[i].events;
        }
    }
    return seen;
}

static size_t wait_count(PlatPoller *poller, int timeout_ms) {
    PlatPollerEvent events[32];
    size_t n = 0;
    if (plat_poller_wait(poller, timeout_ms, events, 32, &n) != ERR_OK) {
        return 999;
    }
    return n;
}

static void test_error_codes(void) {
    PlatPoller *poller = NULL;
    CHECK(plat_poller_create(0, &poller) == ERR_INVALID_ARG && poller == NULL);
    CHECK(plat_poller_create(1, &poller) == ERR_OK && poller != NULL);
    CHECK(plat_poller_backend() != NULL && plat_poller_backend()[0] != '\0');
    SockPair a = {0};
    SockPair b = {0};
    CHECK(pair_open(&a) && pair_open(&b));
    CHECK(plat_poller_add(poller, -1, PLAT_POLLER_IN) == ERR_INVALID_ARG);
    CHECK(plat_poller_add(poller, a.server, PLAT_POLLER_IN) == ERR_OK);
    CHECK(plat_poller_add(poller, a.server, PLAT_POLLER_IN) == ERR_ALREADY_EXISTS);
    CHECK(plat_poller_add(poller, b.server, PLAT_POLLER_IN) == ERR_LIMIT_REACHED);
    CHECK(plat_poller_modify(poller, b.server, PLAT_POLLER_IN) == ERR_NOT_FOUND);
    CHECK(plat_poller_remove(poller, b.server) == ERR_NOT_FOUND);
    CHECK(plat_poller_count(poller) == 1);
    CHECK(plat_poller_remove(poller, a.server) == ERR_OK && plat_poller_count(poller) == 0);
    PlatPollerEvent ev[1];
    size_t n = 0;
    CHECK(plat_poller_wait(poller, 0, ev, 0, &n) == ERR_INVALID_ARG);
    plat_poller_destroy(&poller);
    CHECK(poller == NULL);
    plat_poller_destroy(&poller);
    pair_close(&a);
    pair_close(&b);
}

static void test_level_triggered_read(void) {
    PlatPoller *poller = NULL;
    SockPair p = {0};
    CHECK(plat_poller_create(4, &poller) == ERR_OK && pair_open(&p));
    CHECK(plat_poller_add(poller, p.server, PLAT_POLLER_IN) == ERR_OK);
    CHECK(wait_count(poller, 0) == 0);
    CHECK(plat_send(p.client, "x", 1) == 1);
    CHECK((events_for(poller, p.server, 2000) & PLAT_POLLER_IN) != 0);
    CHECK((events_for(poller, p.server, 0) & PLAT_POLLER_IN) != 0);
    char buf[4];
    CHECK(plat_recv(p.server, buf, sizeof(buf)) == 1);
    CHECK(wait_count(poller, 0) == 0);
    plat_poller_destroy(&poller);
    pair_close(&p);
}

static void test_writable(void) {
    PlatPoller *poller = NULL;
    SockPair p = {0};
    CHECK(plat_poller_create(4, &poller) == ERR_OK && pair_open(&p));
    CHECK(plat_poller_add(poller, p.client, PLAT_POLLER_OUT) == ERR_OK);
    uint32_t seen = events_for(poller, p.client, 2000);
    CHECK((seen & PLAT_POLLER_OUT) != 0 && (seen & PLAT_POLLER_IN) == 0);
    CHECK(plat_poller_modify(poller, p.client, PLAT_POLLER_IN | PLAT_POLLER_OUT) == ERR_OK);
    CHECK((events_for(poller, p.client, 2000) & PLAT_POLLER_OUT) != 0);
    plat_poller_destroy(&poller);
    pair_close(&p);
}

static void test_modify_and_remove(void) {
    PlatPoller *poller = NULL;
    SockPair p = {0};
    CHECK(plat_poller_create(4, &poller) == ERR_OK && pair_open(&p));
    CHECK(plat_send(p.client, "x", 1) == 1);
    CHECK(plat_poller_add(poller, p.server, PLAT_POLLER_IN) == ERR_OK);
    CHECK((events_for(poller, p.server, 2000) & PLAT_POLLER_IN) != 0);
    CHECK(plat_poller_modify(poller, p.server, 0) == ERR_OK);
    CHECK(wait_count(poller, 50) == 0);
    CHECK(plat_poller_modify(poller, p.server, PLAT_POLLER_IN) == ERR_OK);
    CHECK((events_for(poller, p.server, 2000) & PLAT_POLLER_IN) != 0);
    CHECK(plat_poller_remove(poller, p.server) == ERR_OK);
    CHECK(wait_count(poller, 50) == 0);
    CHECK(plat_poller_add(poller, p.server, PLAT_POLLER_IN) == ERR_OK);
    CHECK((events_for(poller, p.server, 2000) & PLAT_POLLER_IN) != 0);
    plat_poller_destroy(&poller);
    pair_close(&p);
}

static void test_peer_close(void) {
    PlatPoller *poller = NULL;
    SockPair p = {0};
    CHECK(plat_poller_create(4, &poller) == ERR_OK && pair_open(&p));
    CHECK(plat_poller_add(poller, p.server, PLAT_POLLER_IN) == ERR_OK);
    plat_socket_close(p.client);
    p.client = -1;
    CHECK((events_for(poller, p.server, 2000) & (PLAT_POLLER_IN | PLAT_POLLER_HUP)) != 0);
    char buf[4];
    CHECK(plat_recv(p.server, buf, sizeof(buf)) == 0);
    plat_poller_destroy(&poller);
    plat_socket_close(p.server);
}

static double now_ms(void) {
    struct timespec ts = {0};
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void test_timeout(void) {
    PlatPoller *poller = NULL;
    SockPair p = {0};
    CHECK(plat_poller_create(4, &poller) == ERR_OK && pair_open(&p));
    CHECK(plat_poller_add(poller, p.server, PLAT_POLLER_IN) == ERR_OK);
    double start = now_ms();
    CHECK(wait_count(poller, 80) == 0);
    CHECK(now_ms() - start >= 60.0);
    plat_poller_destroy(&poller);
    pair_close(&p);
}

static void test_many_one_ready(void) {
    enum { PAIRS = 24 };
    PlatPoller *poller = NULL;
    SockPair pairs[PAIRS];
    CHECK(plat_poller_create(PAIRS, &poller) == ERR_OK);
    for (size_t i = 0; i < PAIRS; i++) {
        CHECK(pair_open(&pairs[i]));
        CHECK(plat_poller_add(poller, pairs[i].server, PLAT_POLLER_IN) == ERR_OK);
    }
    CHECK(plat_poller_remove(poller, pairs[3].server) == ERR_OK);
    CHECK(plat_poller_add(poller, pairs[3].server, PLAT_POLLER_IN) == ERR_OK);
    CHECK(plat_send(pairs[17].client, "y", 1) == 1);
    PlatPollerEvent events[PAIRS * 2];
    size_t n = 0;
    CHECK(plat_poller_wait(poller, 2000, events, PAIRS * 2, &n) == ERR_OK);
    CHECK(n == 1 && events[0].fd == pairs[17].server && (events[0].events & PLAT_POLLER_IN) != 0);
    plat_poller_destroy(&poller);
    for (size_t i = 0; i < PAIRS; i++) {
        pair_close(&pairs[i]);
    }
}

static void test_pollset_basic(void) {
    PlatPollSet *set = NULL;
    SockPair a = {0};
    SockPair b = {0};
    CHECK(plat_pollset_create(4, &set) == ERR_OK && pair_open(&a) && pair_open(&b));
    CHECK(plat_send(b.client, "z", 1) == 1);
    PlatPollFd fds[3] = {plat_pollfd(a.server, POLLIN), plat_pollfd(-1, POLLIN), plat_pollfd(b.server, POLLIN)};
    uint64_t keys[3] = {1, 2, 3};
    int ready = -1;
    CHECK(plat_pollset_poll(set, fds, keys, 3, 2000, &ready) == ERR_OK);
    CHECK(ready == 1 && fds[0].revents == 0 && fds[1].revents == 0 && (fds[2].revents & POLLIN) != 0);
    CHECK(plat_pollset_registered(set) == 2);
    PlatPollFd dup[2] = {plat_pollfd(a.server, POLLIN), plat_pollfd(a.server, POLLOUT)};
    CHECK(plat_pollset_poll(set, dup, keys, 2, 0, &ready) == ERR_INVALID_ARG);
    PlatPollFd one[1] = {plat_pollfd(b.server, POLLIN)};
    CHECK(plat_pollset_poll(set, one, &keys[2], 1, 0, &ready) == ERR_OK && ready == 1);
    CHECK(plat_pollset_registered(set) == 1);
    CHECK(plat_pollset_poll(set, NULL, NULL, 0, 0, &ready) == ERR_OK && ready == 0);
    CHECK(plat_pollset_registered(set) == 0);
    plat_pollset_destroy(&set);
    CHECK(set == NULL);
    pair_close(&a);
    pair_close(&b);
}

static void test_pollset_interest_change(void) {
    PlatPollSet *set = NULL;
    SockPair p = {0};
    CHECK(plat_pollset_create(4, &set) == ERR_OK && pair_open(&p));
    uint64_t key = 7;
    int ready = -1;
    PlatPollFd fd = plat_pollfd(p.server, POLLIN);
    CHECK(plat_pollset_poll(set, &fd, &key, 1, 0, &ready) == ERR_OK && ready == 0);
    fd = plat_pollfd(p.server, POLLIN | POLLOUT);
    CHECK(plat_pollset_poll(set, &fd, &key, 1, 2000, &ready) == ERR_OK && ready == 1);
    CHECK((fd.revents & POLLOUT) != 0 && (fd.revents & POLLIN) == 0);
    fd = plat_pollfd(p.server, POLLIN);
    CHECK(plat_pollset_poll(set, &fd, &key, 1, 0, &ready) == ERR_OK && ready == 0);
    plat_pollset_destroy(&set);
    pair_close(&p);
}

static void test_pollset_fd_reuse(void) {
    PlatPollSet *set = NULL;
    SockPair first = {0};
    CHECK(plat_pollset_create(4, &set) == ERR_OK && pair_open(&first));
    uint64_t key = 100;
    int ready = -1;
    PlatPollFd fd = plat_pollfd(first.server, POLLIN);
    CHECK(plat_pollset_poll(set, &fd, &key, 1, 0, &ready) == ERR_OK && ready == 0);
    pair_close(&first);
    SockPair second = {0};
    CHECK(pair_open(&second));
    CHECK(plat_send(second.client, "r", 1) == 1);
    key = 101;
    fd = plat_pollfd(second.server, POLLIN);
    CHECK(plat_pollset_poll(set, &fd, &key, 1, 2000, &ready) == ERR_OK);
    CHECK(ready == 1 && (fd.revents & POLLIN) != 0);
    CHECK(plat_pollset_registered(set) == 1);
    plat_pollset_destroy(&set);
    pair_close(&second);
}

static void test_pollset_refresh_key(void) {
    PlatPollSet *set = NULL;
    SockPair p = {0};
    CHECK(plat_pollset_create(4, &set) == ERR_OK && pair_open(&p));
    uint64_t key = PLAT_POLLSET_KEY_REFRESH;
    int ready = -1;
    CHECK(plat_send(p.client, "q", 1) == 1);
    for (int i = 0; i < 3; i++) {
        PlatPollFd fd = plat_pollfd(p.server, POLLIN);
        CHECK(plat_pollset_poll(set, &fd, &key, 1, 2000, &ready) == ERR_OK && ready == 1);
        CHECK((fd.revents & POLLIN) != 0);
    }
    plat_pollset_destroy(&set);
    pair_close(&p);
}

int main(void) {
    if (plat_net_init() != ERR_OK) {
        return 1;
    }
    fprintf(stderr, "backend: %s\n", plat_poller_backend());
    RUN_TEST(test_error_codes);
    RUN_TEST(test_level_triggered_read);
    RUN_TEST(test_writable);
    RUN_TEST(test_modify_and_remove);
    RUN_TEST(test_peer_close);
    RUN_TEST(test_timeout);
    RUN_TEST(test_many_one_ready);
    RUN_TEST(test_pollset_basic);
    RUN_TEST(test_pollset_interest_change);
    RUN_TEST(test_pollset_fd_reuse);
    RUN_TEST(test_pollset_refresh_key);
    return test_finish("poller");
}
