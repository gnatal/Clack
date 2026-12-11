#include "platform/plat_net.h"

#include <errno.h>
#include <limits.h>
#include <string.h>

#if defined(_WIN32)
#include <mswsock.h>
#include <stdatomic.h>
#else
#include <fcntl.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

#if defined(MSG_NOSIGNAL)
#define PLAT_SEND_FLAGS MSG_NOSIGNAL
#else
#define PLAT_SEND_FLAGS 0  // macOS: SO_NOSIGPIPE per socket; Windows has no SIGPIPE.
#endif

// ===========================================================================
// Windows: handle conversion and error mapping
// ===========================================================================

#if defined(_WIN32)
static SOCKET plat_sock(int fd) {
    return (fd < 0) ? INVALID_SOCKET : (SOCKET)(uintptr_t)(unsigned int)fd;
}

// See the header: socket handles fit in 24 bits, so this never truncates.
static int plat_fd(SOCKET s) {
    if (s == INVALID_SOCKET || s > (SOCKET)INT_MAX) {
        return -1;
    }
    return (int)s;
}

static int plat_ws_len(size_t len) {
    return (len > (size_t)INT_MAX) ? INT_MAX : (int)len;
}

// Translates the last Winsock error into errno, so callers test errno only.
static void plat_set_errno_from_wsa(void) {
    int wsa = WSAGetLastError();
    switch (wsa) {
    case WSAEWOULDBLOCK: errno = EAGAIN; break;
    case WSAEINPROGRESS: errno = EINPROGRESS; break;
    case WSAEINTR:       errno = EINTR; break;
    case WSAECONNRESET:  errno = ECONNRESET; break;
    case WSAECONNREFUSED: errno = ECONNREFUSED; break;
    case WSAEADDRINUSE:  errno = EADDRINUSE; break;
    case WSAETIMEDOUT:   errno = ETIMEDOUT; break;
    case WSAENOTCONN:    errno = ENOTCONN; break;
    case WSAEMSGSIZE:    errno = EMSGSIZE; break;
    default:             errno = EIO; break;
    }
}

static atomic_int g_wsa_state;  // 0 = not started, 1 = starting, 2 = ready, 3 = failed.

ErrCode plat_net_init(void) {
    int expected = 0;
    if (atomic_compare_exchange_strong(&g_wsa_state, &expected, 1)) {
        WSADATA data;
        int rc = WSAStartup(MAKEWORD(2, 2), &data);
        atomic_store(&g_wsa_state, (rc == 0) ? 2 : 3);
    }
    while (atomic_load(&g_wsa_state) == 1) {
        Sleep(0);  // Another thread is starting Winsock right now.
    }
    return (atomic_load(&g_wsa_state) == 2) ? ERR_OK : ERR_NET;
}

int plat_socket(int family, int type, int protocol) {
    if (plat_net_init() != ERR_OK) {
        errno = EIO;
        return -1;
    }
    // WSA_FLAG_NO_HANDLE_INHERIT: the Windows equivalent of SOCK_CLOEXEC.
    SOCKET s = WSASocketW(family, type, protocol, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (s == INVALID_SOCKET) {
        plat_set_errno_from_wsa();
        return -1;
    }
    if (type == SOCK_DGRAM) {
        // Otherwise an ICMP "port unreachable" from one peer makes the next
        // recvfrom() fail with WSAECONNRESET, stalling a UDP relay loop.
        BOOL report = FALSE;
        DWORD ignored = 0;
        (void)WSAIoctl(s, SIO_UDP_CONNRESET, &report, sizeof(report), NULL, 0, &ignored, NULL, NULL);
    }
    int fd = plat_fd(s);
    if (fd < 0) {
        closesocket(s);
        errno = EMFILE;
    }
    return fd;
}

void plat_socket_close(int fd) {
    if (fd >= 0) {
        closesocket(plat_sock(fd));
    }
}

bool plat_socket_set_nonblocking(int fd) {
    u_long on = 1;
    // FIONBIO is defined as an unsigned bit pattern; ioctlsocket takes it as long.
    return ioctlsocket(plat_sock(fd), (long)FIONBIO, &on) == 0;
}

void plat_socket_shutdown(int fd) {
    if (fd >= 0) {
        shutdown(plat_sock(fd), SD_BOTH);
    }
}

int plat_connect(int fd, const struct sockaddr *addr, socklen_t len) {
    if (connect(plat_sock(fd), addr, len) == 0) {
        return 0;
    }
    int wsa = WSAGetLastError();
    plat_set_errno_from_wsa();
    if (wsa == WSAEWOULDBLOCK) {
        errno = EINPROGRESS;  // Winsock's name for a non-blocking connect in flight.
    }
    return -1;
}

int plat_bind(int fd, const struct sockaddr *addr, socklen_t len) {
    if (bind(plat_sock(fd), addr, len) == 0) {
        return 0;
    }
    plat_set_errno_from_wsa();
    return -1;
}

int plat_listen(int fd, int backlog) {
    if (listen(plat_sock(fd), backlog) == 0) {
        return 0;
    }
    plat_set_errno_from_wsa();
    return -1;
}

int plat_accept(int fd, struct sockaddr *addr, socklen_t *len) {
    SOCKET s = accept(plat_sock(fd), addr, len);
    if (s == INVALID_SOCKET) {
        plat_set_errno_from_wsa();
        return -1;
    }
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
    int out = plat_fd(s);
    if (out < 0) {
        closesocket(s);
        errno = EMFILE;
    }
    return out;
}

int plat_getsockname(int fd, struct sockaddr *addr, socklen_t *len) {
    if (getsockname(plat_sock(fd), addr, len) == 0) {
        return 0;
    }
    plat_set_errno_from_wsa();
    return -1;
}

int plat_getpeername(int fd, struct sockaddr *addr, socklen_t *len) {
    if (getpeername(plat_sock(fd), addr, len) == 0) {
        return 0;
    }
    plat_set_errno_from_wsa();
    return -1;
}

bool plat_setsockopt_int(int fd, int level, int name, int value) {
    if (setsockopt(plat_sock(fd), level, name, (const char *)&value, (int)sizeof(value)) != 0) {
        plat_set_errno_from_wsa();
        return false;
    }
    return true;
}

void plat_socket_set_listen_reuse(int fd) {
    (void)plat_setsockopt_int(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
}

bool plat_getsockopt_int(int fd, int level, int name, int *out_value) {
    int value = 0;
    int len = (int)sizeof(value);
    if (getsockopt(plat_sock(fd), level, name, (char *)&value, &len) != 0) {
        return false;
    }
    *out_value = value;
    return true;
}

ssize_t plat_send(int fd, const void *buf, size_t len) {
    int n = send(plat_sock(fd), (const char *)buf, plat_ws_len(len), 0);
    if (n == SOCKET_ERROR) {
        plat_set_errno_from_wsa();
        return -1;
    }
    return (ssize_t)n;
}

ssize_t plat_recv(int fd, void *buf, size_t len) {
    int n = recv(plat_sock(fd), (char *)buf, plat_ws_len(len), 0);
    if (n == SOCKET_ERROR) {
        plat_set_errno_from_wsa();
        return -1;
    }
    return (ssize_t)n;
}

ssize_t plat_send2(int fd, const void *a, size_t a_len, const void *b, size_t b_len) {
    if (a_len > (size_t)INT_MAX || b_len > (size_t)INT_MAX - a_len) {
        return plat_send(fd, a, a_len);  // Huge: one buffer at a time.
    }
    WSABUF bufs[2] = {
        {.len = (ULONG)a_len, .buf = (CHAR *)a},
        {.len = (ULONG)b_len, .buf = (CHAR *)b},
    };
    DWORD sent = 0;
    if (WSASend(plat_sock(fd), bufs, 2, &sent, 0, NULL, NULL) == SOCKET_ERROR) {
        plat_set_errno_from_wsa();
        return -1;
    }
    return (ssize_t)sent;
}

ssize_t plat_sendto(int fd, const void *buf, size_t len, const struct sockaddr *addr, socklen_t addr_len) {
    int n = sendto(plat_sock(fd), (const char *)buf, plat_ws_len(len), 0, addr, addr_len);
    if (n == SOCKET_ERROR) {
        plat_set_errno_from_wsa();
        return -1;
    }
    return (ssize_t)n;
}

ssize_t plat_recvfrom(int fd, void *buf, size_t len, struct sockaddr *addr, socklen_t *addr_len) {
    int n = recvfrom(plat_sock(fd), (char *)buf, plat_ws_len(len), 0, addr, addr_len);
    if (n == SOCKET_ERROR) {
        plat_set_errno_from_wsa();
        return -1;
    }
    return (ssize_t)n;
}

PlatPollFd plat_pollfd(int fd, short events) {
    PlatPollFd p;
    memset(&p, 0, sizeof(p));
    p.fd = plat_sock(fd);
    p.events = events;
    return p;
}

bool plat_pollfd_is(const PlatPollFd *entry, int fd) {
    return fd >= 0 && entry->fd == plat_sock(fd);
}

int plat_poll(PlatPollFd *fds, size_t count, int timeout_ms) {
    if (count > (size_t)ULONG_MAX) {
        errno = EINVAL;
        return -1;
    }
    int rc = WSAPoll(fds, (ULONG)count, timeout_ms);
    if (rc == SOCKET_ERROR) {
        plat_set_errno_from_wsa();
        return -1;
    }
    return rc;
}

// A connected loopback TCP pair: WSAPoll cannot wait on a pipe. Bound to
// 127.0.0.1 with an ephemeral port, accepted once, then the listener closes,
// so nothing else can connect in between and stay connected unnoticed: the
// accepted peer must be the socket we just connected (checked by port).
ErrCode plat_wake_open(int *out_read_fd, int *out_write_fd) {
    *out_read_fd = -1;
    *out_write_fd = -1;
    int listener = plat_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int writer = plat_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int reader = -1;
    ErrCode err = ERR_NET;
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = (socklen_t)sizeof(addr);
    struct sockaddr_in local = {0};
    socklen_t local_len = (socklen_t)sizeof(local);
    struct sockaddr_in peer = {0};
    socklen_t peer_len = (socklen_t)sizeof(peer);
    if (listener < 0 || writer < 0 || plat_bind(listener, (struct sockaddr *)&addr, len) != 0 ||
        plat_listen(listener, 1) != 0 || plat_getsockname(listener, (struct sockaddr *)&addr, &len) != 0 ||
        plat_connect(writer, (struct sockaddr *)&addr, len) != 0 ||
        plat_getsockname(writer, (struct sockaddr *)&local, &local_len) != 0) {
        goto cleanup;
    }
    reader = plat_accept(listener, (struct sockaddr *)&peer, &peer_len);
    if (reader < 0 || peer.sin_port != local.sin_port || !plat_socket_set_nonblocking(reader) ||
        !plat_socket_set_nonblocking(writer)) {
        goto cleanup;
    }
    plat_setsockopt_int(writer, IPPROTO_TCP, TCP_NODELAY, 1);
    *out_read_fd = reader;
    *out_write_fd = writer;
    reader = -1;
    writer = -1;
    err = ERR_OK;

cleanup:
    plat_socket_close(listener);
    plat_socket_close(reader);
    plat_socket_close(writer);
    return err;
}

void plat_wake_signal(int write_fd) {
    char byte = 1;
    (void)plat_send(write_fd, &byte, 1);
}

void plat_wake_drain(int read_fd) {
    char sink[64];
    while (plat_recv(read_fd, sink, sizeof(sink)) > 0) {
    }
}

void plat_wake_close(int *read_fd, int *write_fd) {
    plat_socket_close(*read_fd);
    plat_socket_close(*write_fd);
    *read_fd = -1;
    *write_fd = -1;
}

// ===========================================================================
// POSIX
// ===========================================================================

#else

ErrCode plat_net_init(void) {
    return ERR_OK;
}

static bool plat_set_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFD, 0);
    return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

int plat_socket(int family, int type, int protocol) {
    int fd = socket(family, type, protocol);
    if (fd >= 0 && !plat_set_cloexec(fd)) {
        close(fd);
        return -1;
    }
#if defined(SO_NOSIGPIPE)
    if (fd >= 0) {
        plat_setsockopt_int(fd, SOL_SOCKET, SO_NOSIGPIPE, 1);
    }
#endif
    return fd;
}

void plat_socket_close(int fd) {
    if (fd >= 0) {
        close(fd);
    }
}

bool plat_socket_set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void plat_socket_shutdown(int fd) {
    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
    }
}

int plat_connect(int fd, const struct sockaddr *addr, socklen_t len) {
    return connect(fd, addr, len);
}

int plat_bind(int fd, const struct sockaddr *addr, socklen_t len) {
    return bind(fd, addr, len);
}

int plat_listen(int fd, int backlog) {
    return listen(fd, backlog);
}

int plat_accept(int fd, struct sockaddr *addr, socklen_t *len) {
    int out = accept(fd, addr, len);
    if (out >= 0 && !plat_set_cloexec(out)) {
        close(out);
        return -1;
    }
#if defined(SO_NOSIGPIPE)
    if (out >= 0) {
        plat_setsockopt_int(out, SOL_SOCKET, SO_NOSIGPIPE, 1);
    }
#endif
    return out;
}

int plat_getsockname(int fd, struct sockaddr *addr, socklen_t *len) {
    return getsockname(fd, addr, len);
}

int plat_getpeername(int fd, struct sockaddr *addr, socklen_t *len) {
    return getpeername(fd, addr, len);
}

bool plat_setsockopt_int(int fd, int level, int name, int value) {
    return setsockopt(fd, level, name, &value, (socklen_t)sizeof(value)) == 0;
}

void plat_socket_set_listen_reuse(int fd) {
    (void)plat_setsockopt_int(fd, SOL_SOCKET, SO_REUSEADDR, 1);
}

bool plat_getsockopt_int(int fd, int level, int name, int *out_value) {
    int value = 0;
    socklen_t len = (socklen_t)sizeof(value);
    if (getsockopt(fd, level, name, &value, &len) != 0) {
        return false;
    }
    *out_value = value;
    return true;
}

ssize_t plat_send(int fd, const void *buf, size_t len) {
    return send(fd, buf, len, PLAT_SEND_FLAGS);
}

ssize_t plat_recv(int fd, void *buf, size_t len) {
    return recv(fd, buf, len, 0);
}

ssize_t plat_send2(int fd, const void *a, size_t a_len, const void *b, size_t b_len) {
    // sendmsg's iovec is not const for historical reasons; it is only read.
    struct iovec iov[2] = {
        {.iov_base = (void *)(uintptr_t)a, .iov_len = a_len},
        {.iov_base = (void *)(uintptr_t)b, .iov_len = b_len},
    };
    struct msghdr msg = {0};
    msg.msg_iov = iov;
    msg.msg_iovlen = 2;
    return sendmsg(fd, &msg, PLAT_SEND_FLAGS);
}

ssize_t plat_sendto(int fd, const void *buf, size_t len, const struct sockaddr *addr, socklen_t addr_len) {
    return sendto(fd, buf, len, PLAT_SEND_FLAGS, addr, addr_len);
}

ssize_t plat_recvfrom(int fd, void *buf, size_t len, struct sockaddr *addr, socklen_t *addr_len) {
    return recvfrom(fd, buf, len, 0, addr, addr_len);
}

PlatPollFd plat_pollfd(int fd, short events) {
    PlatPollFd p = {.fd = fd, .events = events, .revents = 0};
    return p;
}

bool plat_pollfd_is(const PlatPollFd *entry, int fd) {
    return fd >= 0 && entry->fd == fd;
}

int plat_poll(PlatPollFd *fds, size_t count, int timeout_ms) {
    return poll(fds, (nfds_t)count, timeout_ms);
}

ErrCode plat_wake_open(int *out_read_fd, int *out_write_fd) {
    *out_read_fd = -1;
    *out_write_fd = -1;
    int fds[2];
    if (pipe(fds) != 0) {
        return ERR_IO;
    }
    for (int i = 0; i < 2; i++) {
        int flags = fcntl(fds[i], F_GETFL, 0);
        if (flags < 0 || fcntl(fds[i], F_SETFL, flags | O_NONBLOCK) != 0 || !plat_set_cloexec(fds[i])) {
            close(fds[0]);
            close(fds[1]);
            return ERR_IO;
        }
    }
    *out_read_fd = fds[0];
    *out_write_fd = fds[1];
    return ERR_OK;
}

void plat_wake_signal(int write_fd) {
    char byte = 1;
    ssize_t ignored = write(write_fd, &byte, 1);
    (void)ignored;
}

void plat_wake_drain(int read_fd) {
    char sink[64];
    while (read(read_fd, sink, sizeof(sink)) > 0) {
    }
}

void plat_wake_close(int *read_fd, int *write_fd) {
    if (*read_fd >= 0) {
        close(*read_fd);
    }
    if (*write_fd >= 0) {
        close(*write_fd);
    }
    *read_fd = -1;
    *write_fd = -1;
}

#endif
