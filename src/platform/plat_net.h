#ifndef CLACK_PLATFORM_PLAT_NET_H
#define CLACK_PLATFORM_PLAT_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef SHUT_RDWR
#define SHUT_RDWR SD_BOTH
#endif
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#endif

#include "core/err.h"

typedef struct pollfd PlatPollFd;

ErrCode plat_net_init(void);

int plat_socket(int family, int type, int protocol);
void plat_socket_close(int fd);
bool plat_socket_set_nonblocking(int fd);
void plat_socket_shutdown(int fd);

int plat_connect(int fd, const struct sockaddr *addr, socklen_t len);
int plat_bind(int fd, const struct sockaddr *addr, socklen_t len);
int plat_listen(int fd, int backlog);
int plat_accept(int fd, struct sockaddr *addr, socklen_t *len);
int plat_getsockname(int fd, struct sockaddr *addr, socklen_t *len);
int plat_getpeername(int fd, struct sockaddr *addr, socklen_t *len);

bool plat_setsockopt_int(int fd, int level, int name, int value);
void plat_socket_set_listen_reuse(int fd);
bool plat_getsockopt_int(int fd, int level, int name, int *out_value);

ssize_t plat_send(int fd, const void *buf, size_t len);
ssize_t plat_recv(int fd, void *buf, size_t len);
ssize_t plat_send2(int fd, const void *a, size_t a_len, const void *b, size_t b_len);
ssize_t plat_sendto(int fd, const void *buf, size_t len, const struct sockaddr *addr, socklen_t addr_len);
ssize_t plat_recvfrom(int fd, void *buf, size_t len, struct sockaddr *addr, socklen_t *addr_len);

PlatPollFd plat_pollfd(int fd, short events);
bool plat_pollfd_is(const PlatPollFd *entry, int fd);
int plat_pollfd_fd(const PlatPollFd *entry);
int plat_poll(PlatPollFd *fds, size_t count, int timeout_ms);

ErrCode plat_wake_open(int *out_read_fd, int *out_write_fd);
void plat_wake_signal(int write_fd);
void plat_wake_drain(int read_fd);
void plat_wake_close(int *read_fd, int *write_fd);

#endif
