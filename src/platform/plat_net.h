#ifndef CLACK_PLATFORM_PLAT_NET_H
#define CLACK_PLATFORM_PLAT_NET_H

// Sockets on POSIX and Windows (Part 17).
//
// Every module that touches a socket includes this header instead of
// <sys/socket.h>, <netinet/*>, <arpa/inet.h>, <netdb.h> or <poll.h>.
//
// Handles stay `int` everywhere (-1 = none), as OpenSSL's SSL_set_fd does on
// Windows too: a Winsock SOCKET is a kernel handle, and Windows keeps handle
// values below 2^24, so the narrowing in this file is lossless. Only this
// file converts between the two.
//
// The wrappers set `errno` on failure (EAGAIN, EINPROGRESS, EINTR,
// ECONNRESET, ...) on every platform, so callers keep one error-handling
// path. Use plat_socket_close() for sockets, never close(): on Windows a
// socket is not a C runtime file descriptor.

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

// Starts Winsock once per process (no-op elsewhere). Thread-safe; every
// plat_socket() call also makes sure it ran, so forgetting it is harmless.
ErrCode plat_net_init(void);

// A new socket that is not inherited by child processes. -1 on failure.
int plat_socket(int family, int type, int protocol);
void plat_socket_close(int fd);
bool plat_socket_set_nonblocking(int fd);
// shutdown(fd, SHUT_RDWR) under either name.
void plat_socket_shutdown(int fd);

// 0 on success, -1 with errno set. A non-blocking connect that is still
// running fails with errno == EINPROGRESS on every platform.
int plat_connect(int fd, const struct sockaddr *addr, socklen_t len);
int plat_bind(int fd, const struct sockaddr *addr, socklen_t len);
int plat_listen(int fd, int backlog);
// The accepted socket is also not inheritable. -1 with errno set.
int plat_accept(int fd, struct sockaddr *addr, socklen_t *len);
int plat_getsockname(int fd, struct sockaddr *addr, socklen_t *len);
int plat_getpeername(int fd, struct sockaddr *addr, socklen_t *len);

bool plat_setsockopt_int(int fd, int level, int name, int value);
// For a listening socket: rebind right after a restart (SO_REUSEADDR) on
// POSIX. On Windows SO_REUSEADDR would let another process steal the port,
// so it sets SO_EXCLUSIVEADDRUSE instead.
void plat_socket_set_listen_reuse(int fd);
bool plat_getsockopt_int(int fd, int level, int name, int *out_value);

// send/recv never raise SIGPIPE. -1 with errno set (EAGAIN when it would block).
ssize_t plat_send(int fd, const void *buf, size_t len);
ssize_t plat_recv(int fd, void *buf, size_t len);
// Sends two buffers in one call (sendmsg / WSASend), for a wrapped ring.
ssize_t plat_send2(int fd, const void *a, size_t a_len, const void *b, size_t b_len);
ssize_t plat_sendto(int fd, const void *buf, size_t len, const struct sockaddr *addr, socklen_t addr_len);
ssize_t plat_recvfrom(int fd, void *buf, size_t len, struct sockaddr *addr, socklen_t *addr_len);

// poll() / WSAPoll(). Entries made with plat_pollfd(-1, ...) are ignored.
PlatPollFd plat_pollfd(int fd, short events);
// Whether a poll entry watches `fd` (the handle types differ on Windows).
bool plat_pollfd_is(const PlatPollFd *entry, int fd);
int plat_poll(PlatPollFd *fds, size_t count, int timeout_ms);

// The two ends of a self-wake channel for a poll() loop: a non-blocking pipe
// on POSIX, a connected loopback TCP pair on Windows (WSAPoll only polls
// sockets). Close both with plat_wake_close().
ErrCode plat_wake_open(int *out_read_fd, int *out_write_fd);
void plat_wake_signal(int write_fd);  // Never blocks; a full channel already means "wake".
void plat_wake_drain(int read_fd);
void plat_wake_close(int *read_fd, int *write_fd);

#endif
