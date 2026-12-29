#include <string.h>

#include "platform/plat_udp.h"
#include "test_util.h"

static bool exchange(const PlatUdpSocket *from, const PlatUdpSocket *to, const PlatUdpAddr *dest,
                     PlatUdpAddr *out_sender) {
    if (plat_udp_send(from->fd, "ping", 4, dest) != 4) {
        return false;
    }
    PlatPollFd ready = plat_pollfd(to->fd, POLLIN);
    if (plat_poll(&ready, 1, 2000) != 1) {
        return false;
    }
    char buf[8] = {0};
    return plat_udp_recv(to->fd, buf, sizeof(buf), out_sender) == 4 && memcmp(buf, "ping", 4) == 0;
}

static void test_dual_stack_round_trip(void) {
    PlatUdpSocket any = {.fd = -1};
    PlatUdpSocket v4 = {.fd = -1};
    CHECK(plat_udp_open(PLAT_UDP_ANY, 0, &any) == ERR_OK && any.port != 0);
    CHECK(plat_udp_open(PLAT_UDP_LOOPBACK_V4, 0, &v4) == ERR_OK && v4.port != 0);

    PlatUdpAddr dest = {0};
    PlatUdpAddr sender = {0};
    uint32_t ip = 0;
    CHECK(plat_udp_resolve("127.0.0.1", any.port, &dest));
    CHECK(exchange(&v4, &any, &dest, &sender));
    CHECK(plat_udp_addr_get_ipv4(&sender, &ip) && ip == INADDR_LOOPBACK);
    CHECK(plat_udp_addr_port(&sender) == v4.port);
    CHECK(exchange(&any, &v4, &sender, &dest));
    CHECK(plat_udp_addr_port(&dest) == any.port);

    PlatUdpSocket v6 = {.fd = -1};
    if (any.family == AF_INET6 && plat_udp_open(PLAT_UDP_LOOPBACK_V6, 0, &v6) == ERR_OK) {
        CHECK(plat_udp_resolve("::1", any.port, &dest));
        CHECK(exchange(&v6, &any, &dest, &sender));
        CHECK(!plat_udp_addr_get_ipv4(&sender, &ip));
        CHECK(exchange(&any, &v6, &sender, &dest));
    }
    plat_socket_close(any.fd);
    plat_socket_close(v4.fd);
    plat_socket_close(v6.fd);
}

static void test_address_for_socket(void) {
    PlatUdpAddr v4 = plat_udp_addr_from_ipv4(0xC0000207u, 7200);
    PlatUdpSocket dual = {.fd = -1, .family = AF_INET6};
    PlatUdpSocket only_v4 = {.fd = -1, .family = AF_INET};
    PlatUdpAddr mapped = {0};
    PlatUdpAddr same = {0};
    uint32_t ip = 0;
    CHECK(plat_udp_addr_for_socket(&v4, &dual, &mapped) && mapped.addr.ss_family == AF_INET6);
    CHECK(plat_udp_addr_get_ipv4(&mapped, &ip) && ip == 0xC0000207u && plat_udp_addr_port(&mapped) == 7200);
    CHECK(plat_udp_addr_for_socket(&v4, &only_v4, &same) && same.addr.ss_family == AF_INET);
    CHECK(!plat_udp_addr_for_socket(&mapped, &only_v4, &same));
}

static void test_address_from_ip_bytes(void) {
    uint8_t ip[PLAT_UDP_IP_BYTES] = {0};
    PlatUdpAddr out = {0};
    uint32_t ipv4 = 0;
    CHECK(!plat_udp_addr_from_ip(ip, 7200, &out));
    plat_udp_ip_from_ipv4(0xC0000207u, ip);
    CHECK(!plat_udp_addr_from_ip(ip, 0, &out));
    CHECK(plat_udp_addr_from_ip(ip, 7200, &out) && out.addr.ss_family == AF_INET);
    CHECK(plat_udp_addr_get_ipv4(&out, &ipv4) && ipv4 == 0xC0000207u && plat_udp_addr_port(&out) == 7200);
    CHECK(inet_pton(AF_INET6, "2001:db8::5", ip) == 1);
    CHECK(plat_udp_addr_from_ip(ip, 7200, &out) && out.addr.ss_family == AF_INET6);
    CHECK(!plat_udp_addr_get_ipv4(&out, &ipv4) && plat_udp_addr_port(&out) == 7200);
    CHECK(!plat_udp_peer_ip(-1, ip) && !plat_udp_addr_from_ip(ip, 7200, &out));
}

static void test_resolve_refuses_bad_input(void) {
    PlatUdpAddr out = {0};
    CHECK(!plat_udp_resolve(NULL, 7200, &out));
    CHECK(!plat_udp_resolve("", 7200, &out));
    CHECK(!plat_udp_resolve("127.0.0.1", 0, &out));
    CHECK(plat_udp_open(PLAT_UDP_ANY, 0, NULL) == ERR_INVALID_ARG);
}

int main(void) {
    if (plat_net_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_dual_stack_round_trip);
    RUN_TEST(test_address_for_socket);
    RUN_TEST(test_address_from_ip_bytes);
    RUN_TEST(test_resolve_refuses_bad_input);
    return test_finish("platform_udp");
}
