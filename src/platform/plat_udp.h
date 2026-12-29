#ifndef CLACK_PLATFORM_PLAT_UDP_H
#define CLACK_PLATFORM_PLAT_UDP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "platform/plat_net.h"

#define PLAT_UDP_IP_BYTES 16u

typedef enum {
    PLAT_UDP_ANY,
    PLAT_UDP_LOOPBACK_V4,
    PLAT_UDP_LOOPBACK_V6,
} PlatUdpScope;

typedef struct {
    struct sockaddr_storage addr;
    socklen_t len;
} PlatUdpAddr;

typedef struct {
    int fd;
    int family;
    uint16_t port;
} PlatUdpSocket;

ErrCode plat_udp_open(PlatUdpScope scope, uint16_t port, PlatUdpSocket *out_socket);

PlatUdpAddr plat_udp_addr_from_ipv4(uint32_t ip_host_order, uint16_t port);
bool plat_udp_addr_get_ipv4(const PlatUdpAddr *addr, uint32_t *out_ip_host_order);
bool plat_udp_addr_from_ip(const uint8_t ip[PLAT_UDP_IP_BYTES], uint16_t port, PlatUdpAddr *out_addr);
void plat_udp_ip_from_ipv4(uint32_t ip_host_order, uint8_t out_ip[PLAT_UDP_IP_BYTES]);
bool plat_udp_peer_ip(int connected_fd, uint8_t out_ip[PLAT_UDP_IP_BYTES]);
uint16_t plat_udp_addr_port(const PlatUdpAddr *addr);
bool plat_udp_addr_for_socket(const PlatUdpAddr *addr, const PlatUdpSocket *socket, PlatUdpAddr *out_addr);

bool plat_udp_has_route(const PlatUdpAddr *addr);
bool plat_udp_resolve(const char *host, uint16_t port, PlatUdpAddr *out_addr);

ssize_t plat_udp_send(int fd, const void *buf, size_t len, const PlatUdpAddr *to);
ssize_t plat_udp_recv(int fd, void *buf, size_t len, PlatUdpAddr *out_from);

#endif
