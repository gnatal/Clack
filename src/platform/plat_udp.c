#include "platform/plat_udp.h"

#include <stdio.h>
#include <string.h>

#define IPV4_MAPPED_PREFIX_BYTES 12u

static const uint8_t IPV4_MAPPED_PREFIX[IPV4_MAPPED_PREFIX_BYTES] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};

static PlatUdpAddr udp_addr_from_v4(const struct sockaddr_in *sin) {
    PlatUdpAddr out = {0};
    memcpy(&out.addr, sin, sizeof(*sin));
    out.len = (socklen_t)sizeof(*sin);
    return out;
}

static PlatUdpAddr udp_addr_from_v6(const struct sockaddr_in6 *sin6) {
    PlatUdpAddr out = {0};
    memcpy(&out.addr, sin6, sizeof(*sin6));
    out.len = (socklen_t)sizeof(*sin6);
    return out;
}

static struct sockaddr_in udp_addr_as_v4(const PlatUdpAddr *addr) {
    struct sockaddr_in sin = {0};
    memcpy(&sin, &addr->addr, sizeof(sin));
    return sin;
}

static struct sockaddr_in6 udp_addr_as_v6(const PlatUdpAddr *addr) {
    struct sockaddr_in6 sin6 = {0};
    memcpy(&sin6, &addr->addr, sizeof(sin6));
    return sin6;
}

PlatUdpAddr plat_udp_addr_from_ipv4(uint32_t ip_host_order, uint16_t port) {
    struct sockaddr_in sin = {0};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(ip_host_order);
    sin.sin_port = htons(port);
    return udp_addr_from_v4(&sin);
}

bool plat_udp_addr_get_ipv4(const PlatUdpAddr *addr, uint32_t *out_ip_host_order) {
    if (addr->addr.ss_family == AF_INET) {
        *out_ip_host_order = ntohl(udp_addr_as_v4(addr).sin_addr.s_addr);
        return true;
    }
    if (addr->addr.ss_family != AF_INET6) {
        return false;
    }
    struct sockaddr_in6 sin6 = udp_addr_as_v6(addr);
    uint8_t ip[sizeof(sin6.sin6_addr)];
    memcpy(ip, &sin6.sin6_addr, sizeof(ip));
    if (memcmp(ip, IPV4_MAPPED_PREFIX, sizeof(IPV4_MAPPED_PREFIX)) != 0) {
        return false;
    }
    uint32_t ip_be = 0;
    memcpy(&ip_be, &ip[IPV4_MAPPED_PREFIX_BYTES], sizeof(ip_be));
    *out_ip_host_order = ntohl(ip_be);
    return true;
}

bool plat_udp_addr_from_ip(const uint8_t ip[PLAT_UDP_IP_BYTES], uint16_t port, PlatUdpAddr *out_addr) {
    static const uint8_t NO_IP[PLAT_UDP_IP_BYTES] = {0};
    if (port == 0 || memcmp(ip, NO_IP, sizeof(NO_IP)) == 0) {
        return false;
    }
    struct sockaddr_in6 sin6 = {0};
    sin6.sin6_family = AF_INET6;
    sin6.sin6_port = htons(port);
    memcpy(&sin6.sin6_addr, ip, PLAT_UDP_IP_BYTES);
    PlatUdpAddr addr = udp_addr_from_v6(&sin6);
    uint32_t ipv4 = 0;
    *out_addr = plat_udp_addr_get_ipv4(&addr, &ipv4) ? plat_udp_addr_from_ipv4(ipv4, port) : addr;
    return true;
}

void plat_udp_ip_from_ipv4(uint32_t ip_host_order, uint8_t out_ip[PLAT_UDP_IP_BYTES]) {
    uint32_t ip_be = htonl(ip_host_order);
    memcpy(out_ip, IPV4_MAPPED_PREFIX, sizeof(IPV4_MAPPED_PREFIX));
    memcpy(&out_ip[IPV4_MAPPED_PREFIX_BYTES], &ip_be, sizeof(ip_be));
}

static bool udp_ip_is_link_local(const uint8_t ip[PLAT_UDP_IP_BYTES]) {
    return ip[0] == 0xFEu && (ip[1] & 0xC0u) == 0x80u;
}

bool plat_udp_peer_ip(int connected_fd, uint8_t out_ip[PLAT_UDP_IP_BYTES]) {
    memset(out_ip, 0, PLAT_UDP_IP_BYTES);
    PlatUdpAddr peer = {.len = (socklen_t)sizeof(peer.addr)};
    if (plat_getpeername(connected_fd, (struct sockaddr *)&peer.addr, &peer.len) != 0) {
        return false;
    }
    uint32_t ipv4 = 0;
    if (plat_udp_addr_get_ipv4(&peer, &ipv4)) {
        plat_udp_ip_from_ipv4(ipv4, out_ip);
        return true;
    }
    if (peer.addr.ss_family != AF_INET6) {
        return false;
    }
    struct sockaddr_in6 sin6 = udp_addr_as_v6(&peer);
    uint8_t ip[PLAT_UDP_IP_BYTES];
    memcpy(ip, &sin6.sin6_addr, sizeof(ip));
    if (udp_ip_is_link_local(ip)) {
        return false;
    }
    memcpy(out_ip, ip, sizeof(ip));
    return true;
}

uint16_t plat_udp_addr_port(const PlatUdpAddr *addr) {
    if (addr->addr.ss_family == AF_INET6) {
        return ntohs(udp_addr_as_v6(addr).sin6_port);
    }
    return ntohs(udp_addr_as_v4(addr).sin_port);
}

bool plat_udp_addr_for_socket(const PlatUdpAddr *addr, const PlatUdpSocket *socket, PlatUdpAddr *out_addr) {
    if ((int)addr->addr.ss_family == socket->family) {
        *out_addr = *addr;
        return true;
    }
    if (addr->addr.ss_family != AF_INET || socket->family != AF_INET6) {
        return false;
    }
    struct sockaddr_in sin = udp_addr_as_v4(addr);
    uint8_t ip[sizeof(struct in6_addr)];
    memcpy(ip, IPV4_MAPPED_PREFIX, sizeof(IPV4_MAPPED_PREFIX));
    memcpy(&ip[IPV4_MAPPED_PREFIX_BYTES], &sin.sin_addr, sizeof(sin.sin_addr));
    struct sockaddr_in6 sin6 = {0};
    sin6.sin6_family = AF_INET6;
    sin6.sin6_port = sin.sin_port;
    memcpy(&sin6.sin6_addr, ip, sizeof(ip));
    *out_addr = udp_addr_from_v6(&sin6);
    return true;
}

static PlatUdpAddr udp_bind_addr(int family, bool is_loopback, uint16_t port) {
    if (family == AF_INET) {
        return plat_udp_addr_from_ipv4(is_loopback ? INADDR_LOOPBACK : INADDR_ANY, port);
    }
    struct sockaddr_in6 sin6 = {0};
    sin6.sin6_family = AF_INET6;
    sin6.sin6_addr = is_loopback ? in6addr_loopback : in6addr_any;
    sin6.sin6_port = htons(port);
    return udp_addr_from_v6(&sin6);
}

static ErrCode udp_open_family(int family, bool is_loopback, uint16_t port, PlatUdpSocket *out) {
    int fd = plat_socket(family, SOCK_DGRAM, 0);
    if (fd < 0) {
        return ERR_NET;
    }
    if (port != 0) {
        plat_socket_set_listen_reuse(fd);
    }
    bool is_ready = true;
    if (family == AF_INET6) {
        is_ready = plat_setsockopt_int(fd, IPPROTO_IPV6, IPV6_V6ONLY, is_loopback ? 1 : 0);
    }
    PlatUdpAddr bound = udp_bind_addr(family, is_loopback, port);
    is_ready = is_ready && plat_bind(fd, (const struct sockaddr *)&bound.addr, bound.len) == 0 &&
               plat_socket_set_nonblocking(fd) &&
               plat_getsockname(fd, (struct sockaddr *)&bound.addr, &bound.len) == 0;
    if (!is_ready) {
        plat_socket_close(fd);
        return ERR_NET;
    }
    *out = (PlatUdpSocket){.fd = fd, .family = family, .port = plat_udp_addr_port(&bound)};
    return ERR_OK;
}

ErrCode plat_udp_open(PlatUdpScope scope, uint16_t port, PlatUdpSocket *out_socket) {
    if (out_socket == NULL) {
        return ERR_INVALID_ARG;
    }
    *out_socket = (PlatUdpSocket){.fd = -1};
    switch (scope) {
    case PLAT_UDP_LOOPBACK_V4: return udp_open_family(AF_INET, true, port, out_socket);
    case PLAT_UDP_LOOPBACK_V6: return udp_open_family(AF_INET6, true, port, out_socket);
    case PLAT_UDP_ANY:         break;
    }
    if (udp_open_family(AF_INET6, false, port, out_socket) == ERR_OK) {
        return ERR_OK;
    }
    return udp_open_family(AF_INET, false, port, out_socket);
}

bool plat_udp_has_route(const PlatUdpAddr *addr) {
    int fd = plat_socket(addr->addr.ss_family, SOCK_DGRAM, 0);
    if (fd < 0) {
        return false;
    }
    bool has_route = plat_connect(fd, (const struct sockaddr *)&addr->addr, addr->len) == 0;
    plat_socket_close(fd);
    return has_route;
}

static bool udp_pick_family(const struct addrinfo *list, int family, PlatUdpAddr *out) {
    for (const struct addrinfo *ai = list; ai != NULL; ai = ai->ai_next) {
        if (ai->ai_family != family || (size_t)ai->ai_addrlen > sizeof(out->addr)) {
            continue;
        }
        PlatUdpAddr candidate = {0};
        memcpy(&candidate.addr, ai->ai_addr, (size_t)ai->ai_addrlen);
        candidate.len = (socklen_t)ai->ai_addrlen;
        if (plat_udp_has_route(&candidate)) {
            *out = candidate;
            return true;
        }
    }
    return false;
}

bool plat_udp_resolve(const char *host, uint16_t port, PlatUdpAddr *out_addr) {
    if (host == NULL || host[0] == '\0' || port == 0 || out_addr == NULL) {
        return false;
    }
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    struct addrinfo *list = NULL;
    if (getaddrinfo(host, port_text, &hints, &list) != 0 || list == NULL) {
        return false;
    }
    bool is_found = udp_pick_family(list, AF_INET, out_addr) || udp_pick_family(list, AF_INET6, out_addr);
    freeaddrinfo(list);
    return is_found;
}

ssize_t plat_udp_send(int fd, const void *buf, size_t len, const PlatUdpAddr *to) {
    return plat_sendto(fd, buf, len, (const struct sockaddr *)&to->addr, to->len);
}

ssize_t plat_udp_recv(int fd, void *buf, size_t len, PlatUdpAddr *out_from) {
    *out_from = (PlatUdpAddr){.len = (socklen_t)sizeof(out_from->addr)};
    return plat_recvfrom(fd, buf, len, (struct sockaddr *)&out_from->addr, &out_from->len);
}
