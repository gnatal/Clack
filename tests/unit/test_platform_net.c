// Part 17: the socket layer (platform/plat_net.h) behaves the same on
// POSIX and Windows: the self-wake channel, a loopback TCP round trip with
// non-blocking connect / accept / send2 / recv, and errno on would-block.

#include <errno.h>
#include <string.h>

#include "platform/plat_net.h"
#include "test_util.h"

static bool readable(int fd, int timeout_ms) {
    PlatPollFd p = plat_pollfd(fd, POLLIN);
    return plat_poll(&p, 1, timeout_ms) == 1 && (p.revents & POLLIN) != 0;
}

static void test_wake_channel(void) {
    int rd = -1;
    int wr = -1;
    CHECK(plat_wake_open(&rd, &wr) == ERR_OK && rd >= 0 && wr >= 0);
    CHECK(!readable(rd, 0));
    for (int i = 0; i < 1000; i++) {
        plat_wake_signal(wr);  // Never blocks, even when the channel is full.
    }
    CHECK(readable(rd, 1000));
    plat_wake_drain(rd);
    CHECK(!readable(rd, 0));
    PlatPollFd entry = plat_pollfd(rd, POLLIN);
    CHECK(plat_pollfd_is(&entry, rd) && !plat_pollfd_is(&entry, wr) && !plat_pollfd_is(&entry, -1));
    plat_wake_close(&rd, &wr);
    CHECK(rd == -1 && wr == -1);
}

static int listen_loopback(uint16_t *out_port) {
    int fd = plat_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = (socklen_t)sizeof(addr);
    plat_socket_set_listen_reuse(fd);
    if (fd < 0 || plat_bind(fd, (struct sockaddr *)&addr, len) != 0 || plat_listen(fd, 4) != 0 ||
        plat_getsockname(fd, (struct sockaddr *)&addr, &len) != 0) {
        plat_socket_close(fd);
        return -1;
    }
    *out_port = ntohs(addr.sin_port);
    return fd;
}

static void test_tcp_round_trip(void) {
    uint16_t port = 0;
    int listener = listen_loopback(&port);
    CHECK(listener >= 0 && port != 0);
    int client = plat_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(client >= 0 && plat_socket_set_nonblocking(client));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    int rc = plat_connect(client, (struct sockaddr *)&addr, (socklen_t)sizeof(addr));
    CHECK(rc == 0 || errno == EINPROGRESS);
    CHECK(readable(listener, 2000));
    int server = plat_accept(listener, NULL, NULL);
    CHECK(server >= 0 && plat_socket_set_nonblocking(server));
    PlatPollFd w = plat_pollfd(client, POLLOUT);
    CHECK(plat_poll(&w, 1, 2000) == 1);
    int so_error = -1;
    CHECK(plat_getsockopt_int(client, SOL_SOCKET, SO_ERROR, &so_error) && so_error == 0);
    CHECK(plat_setsockopt_int(client, IPPROTO_TCP, TCP_NODELAY, 1));

    char buf[16] = {0};
    CHECK(plat_recv(server, buf, sizeof(buf)) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    CHECK(plat_send2(client, "hello ", 6, "world", 5) == 11);
    CHECK(readable(server, 2000));
    size_t got = 0;
    while (got < 11 && readable(server, 2000)) {
        ssize_t n = plat_recv(server, buf + got, sizeof(buf) - 1 - got);
        if (n <= 0) {
            break;
        }
        got += (size_t)n;
    }
    CHECK(got == 11 && memcmp(buf, "hello world", 11) == 0);
    plat_socket_close(client);
    CHECK(readable(server, 2000) && plat_recv(server, buf, sizeof(buf)) == 0);  // Orderly EOF.
    plat_socket_close(server);
    plat_socket_close(listener);
}

int main(void) {
    if (plat_net_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_wake_channel);
    RUN_TEST(test_tcp_round_trip);
    return test_finish("platform_net");
}
