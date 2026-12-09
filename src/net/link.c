#include "net/link.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include "core/ringbuf.h"

_Static_assert(PROTO_KEY_BYTES == CRYPTO_PUBLIC_KEY_BYTES, "protocol/crypto key size mismatch");
_Static_assert(PROTO_IDENTITY_BYTES == AUTH_IDENTITY_PUBLIC_BYTES, "identity key size mismatch");
_Static_assert(PROTO_SIGNATURE_BYTES == AUTH_SIGNATURE_BYTES, "signature size mismatch");

// Power-of-two ingress ring buffer per connection (128 KiB): holds one max
// frame plus pipelined frames without memmove.
#define LINK_RX_RING_BYTES (128u * 1024u)
// TLS hands back one record (<= 16 KiB) per read: allow more passes per
// readiness event so one poll() drains a burst, but stay bounded so a fast
// sender cannot starve every other connection of the hub.
#define LINK_MAX_READ_PASSES_PLAIN 2
#define LINK_MAX_READ_PASSES_TLS   32

#if defined(MSG_NOSIGNAL)
#define LINK_SEND_FLAGS MSG_NOSIGNAL
#else
#define LINK_SEND_FLAGS 0  // macOS: SIGPIPE is suppressed per socket via SO_NOSIGPIPE.
#endif

typedef enum {
    LINK_AWAIT_HELLO,          // Our HELLO is queued; waiting for the peer's.
    LINK_AWAIT_STREAM_HEADER,  // Keys derived; waiting for the peer's stream header.
    LINK_SECURE,               // Encrypted packets flow both ways.
} LinkState;

struct Link {
    int fd;
    TlsConn *tls;  // Optional outer TLS 1.3 layer (Part 13); owned.
    LinkState state;
    ProtoDirection inbound;
    CryptoSession *crypto;
    const LinkIdentity *identity;  // Hub only; borrowed.
    bool has_peer_identity;
    uint8_t peer_identity[AUTH_IDENTITY_PUBLIC_BYTES];
    int64_t handshake_deadline_ms;
    uint8_t last_rx_flags;
    RingBuf rx;
    RingBuf tx;
    // Scratch used only when a single inbound frame straddles the RX ring wrap.
    uint8_t rx_wrap[CLACK_MAX_FRAME_SIZE];
    // Decrypted inbound packet. Decoded slices point here until the next read,
    // so nothing else may write to it.
    uint8_t plain[CLACK_MAX_FRAME_SIZE];
    // Scratch used only when an outbound encrypted frame straddles TX ring wrap.
    uint8_t tx_wrap[PROTO_MAX_PACKET_BYTES + CRYPTO_STREAM_ABYTES];
};

// ===========================================================================
// Socket helpers
// ===========================================================================

int64_t link_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

ErrCode link_set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return ERR_IO;
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        return ERR_IO;
    }
    return ERR_OK;
}

ErrCode link_configure_socket(int fd) {
    if (link_set_nonblocking(fd) != ERR_OK) {
        return ERR_IO;
    }
    int one = 1;
    // Chat messages are small: disable Nagle's algorithm immediately on every
    // client and server TCP socket to avoid 40-200 ms buffering stalls.
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) < 0 &&
        errno != ENOPROTOOPT && errno != EOPNOTSUPP) {
        return ERR_IO;
    }
#if defined(SO_NOSIGPIPE)
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    return ERR_OK;
}

bool link_socket_has_nodelay(int fd) {
    if (fd < 0) {
        return false;
    }
    int flag = 0;
    socklen_t len = sizeof(flag);
    return getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &flag, &len) == 0 && flag != 0;
}

// ===========================================================================
// Outbound (zero-memmove TX ring buffer)
// ===========================================================================

static ErrCode link_queue_frame(Link *link, uint8_t opcode, const uint8_t *payload, size_t len) {
    size_t needed = PROTO_FRAME_HEADER_BYTES + len;
    if (len > CLACK_MAX_FRAME_SIZE || needed > ringbuf_writable(&link->tx)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    ProtoFrameHeader hdr = {
        .payload_len = (uint32_t)len,
        .opcode = opcode,
        .flags = PROTO_FLAG_NONE,
    };
    uint8_t raw_hdr[PROTO_FRAME_HEADER_BYTES];
    ErrCode err = proto_frame_encode_header(&hdr, raw_hdr);
    if (err != ERR_OK) {
        return err;
    }
    err = ringbuf_write(&link->tx, raw_hdr, sizeof(raw_hdr));
    if (err == ERR_OK) {
        err = ringbuf_write(&link->tx, payload, len);
    }
    return err;
}

static ErrCode link_encrypt_queue(Link *link, const ProtoFrameHeader *routing_hdr,
                                  const uint8_t *encoded, size_t encoded_len) {
    if (encoded_len == 0 || encoded_len > PROTO_MAX_PACKET_BYTES ||
        encoded_len + CRYPTO_STREAM_ABYTES > CLACK_MAX_FRAME_SIZE) {
        return ERR_FRAME_TOO_LARGE;
    }
    // Check room before encrypting: a secretstream message advances the
    // stream state and cannot be "unsent" if it then fails to fit.
    size_t cipher_cap = encoded_len + CRYPTO_STREAM_ABYTES;
    size_t needed = PROTO_FRAME_HEADER_BYTES + cipher_cap;
    if (ringbuf_writable(&link->tx) < needed) {
        return ERR_BUFFER_TOO_SMALL;
    }
    // Fast path: if a contiguous writable span holds header + ciphertext,
    // encrypt directly into the TX ring buffer without touching tx_wrap.
    uint8_t *span = NULL;
    size_t span_len = 0;
    ringbuf_write_span(&link->tx, &span, &span_len);
    size_t cipher_len = 0;
    if (span_len >= needed) {
        ErrCode err = crypto_session_encrypt(link->crypto, bytes_make(encoded, encoded_len),
                                             &span[PROTO_FRAME_HEADER_BYTES], cipher_cap, &cipher_len);
        if (err != ERR_OK) {
            return err;
        }
        ProtoFrameHeader hdr = *routing_hdr;
        hdr.payload_len = (uint32_t)cipher_len;
        hdr.reserved = 0u;
        err = proto_frame_encode_header(&hdr, span);
        if (err != ERR_OK) {
            return err;
        }
        ringbuf_commit_write(&link->tx, PROTO_FRAME_HEADER_BYTES + cipher_len);
        return ERR_OK;
    }
    // Wrap path: encrypt into scratch, then split-copy into the ring buffer.
    ErrCode err = crypto_session_encrypt(link->crypto, bytes_make(encoded, encoded_len),
                                         link->tx_wrap, sizeof(link->tx_wrap), &cipher_len);
    if (err != ERR_OK) {
        return err;
    }
    ProtoFrameHeader hdr = *routing_hdr;
    hdr.payload_len = (uint32_t)cipher_len;
    hdr.reserved = 0u;
    uint8_t raw_hdr[PROTO_FRAME_HEADER_BYTES];
    err = proto_frame_encode_header(&hdr, raw_hdr);
    if (err == ERR_OK) {
        err = ringbuf_write(&link->tx, raw_hdr, sizeof(raw_hdr));
    }
    if (err == ERR_OK) {
        err = ringbuf_write(&link->tx, link->tx_wrap, cipher_len);
    }
    return err;
}

ErrCode link_send_raw_frame(Link *link, const ProtoFrameHeader *hdr, ByteSlice encoded_payload) {
    if (link == NULL || hdr == NULL || encoded_payload.ptr == NULL || encoded_payload.len == 0) {
        return ERR_INVALID_ARG;
    }
    if (link->state != LINK_SECURE) {
        return ERR_NOT_CONNECTED;
    }
    return link_encrypt_queue(link, hdr, encoded_payload.ptr, encoded_payload.len);
}

ErrCode link_send_packet(Link *link, const Packet *packet) {
    if (link == NULL || packet == NULL) {
        return ERR_INVALID_ARG;
    }
    if (link->state != LINK_SECURE) {
        return ERR_NOT_CONNECTED;
    }
    uint8_t encoded[PROTO_MAX_PACKET_BYTES];
    size_t encoded_len = 0;
    ErrCode err = proto_packet_encode(packet, encoded, sizeof(encoded), &encoded_len);
    if (err == ERR_OK) {
        ProtoFrameHeader hdr =
            proto_packet_frame_header(packet, encoded_len + CRYPTO_STREAM_ABYTES, PROTO_FLAG_NONE);
        err = link_encrypt_queue(link, &hdr, encoded, encoded_len);
    }
    // An AUTH holds a password or a token: leave no plaintext copy behind.
    if (packet->type == PACKET_AUTH) {
        crypto_wipe(encoded, sizeof(encoded));
    }
    return err;
}

// TLS path: one span at a time (OpenSSL takes a single buffer).
static ErrCode link_flush_tls(Link *link) {
    if (!tls_conn_handshake_done(link->tls)) {
        ErrCode err = tls_conn_handshake(link->tls);
        if (err != ERR_OK || !tls_conn_handshake_done(link->tls)) {
            return err;  // Waiting for the peer, or a handshake failure.
        }
    }
    while (ringbuf_readable(&link->tx) > 0) {
        const uint8_t *p1 = NULL;
        const uint8_t *p2 = NULL;
        size_t l1 = 0;
        size_t l2 = 0;
        ringbuf_read_spans(&link->tx, &p1, &l1, &p2, &l2);
        size_t written = 0;
        ErrCode err = tls_conn_write(link->tls, p1, l1, &written);
        if (err != ERR_OK) {
            return (err == ERR_PEER_CLOSED) ? ERR_NET : err;
        }
        if (written == 0) {
            break;  // Would block.
        }
        ringbuf_consume(&link->tx, written);
    }
    return ERR_OK;
}

ErrCode link_flush(Link *link) {
    if (link->tls != NULL) {
        return link_flush_tls(link);
    }
    while (ringbuf_readable(&link->tx) > 0) {
        const uint8_t *p1 = NULL;
        const uint8_t *p2 = NULL;
        size_t l1 = 0;
        size_t l2 = 0;
        ringbuf_read_spans(&link->tx, &p1, &l1, &p2, &l2);
        ssize_t n = 0;
        size_t want = l1 + l2;
        if (l2 == 0u) {
            n = send(link->fd, p1, l1, LINK_SEND_FLAGS);
        } else {
            // Scatter-gather sendmsg flushes a wrapped TX ring in one syscall.
            struct iovec iov[2] = {
                {.iov_base = (void *)(uintptr_t)p1, .iov_len = l1},
                {.iov_base = (void *)(uintptr_t)p2, .iov_len = l2},
            };
            struct msghdr msg = {0};
            msg.msg_iov = iov;
            msg.msg_iovlen = 2;
            n = sendmsg(link->fd, &msg, LINK_SEND_FLAGS);
        }
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                break;
            }
            return ERR_NET;
        }
        ringbuf_consume(&link->tx, (size_t)n);
        if ((size_t)n < want) {
            break;  // Kernel send buffer is full for now.
        }
    }
    return ERR_OK;
}

// ===========================================================================
// Inbound frame handling (one function per handshake stage)
// ===========================================================================

// A client accepts only a hub hello whose key-exchange key is signed by
// the identity it carries. Whether that identity is the expected one is
// decided later, in on_secured (the pin lives with the transport).
static ErrCode link_check_peer_identity(Link *link, const ProtoHello *hello) {
    if (link->inbound != PROTO_DIR_TO_CLIENT) {
        return ERR_OK;  // Hubs do not authenticate clients here: AUTH does.
    }
    if (!hello->has_identity) {
        return ERR_MALFORMED_PACKET;
    }
    if (!auth_hello_verify(hello->identity, hello->key, hello->signature)) {
        return ERR_CRYPTO;
    }
    link->has_peer_identity = true;
    memcpy(link->peer_identity, hello->identity, sizeof(link->peer_identity));
    return ERR_OK;
}

static ErrCode link_on_hello(Link *link, const ProtoFrameHeader *hdr, ByteSlice payload) {
    if (hdr->opcode != PROTO_OP_HELLO) {
        return ERR_MALFORMED_PACKET;
    }
    ProtoHello hello = {0};
    ErrCode err = proto_hello_decode(payload, &hello);
    if (err == ERR_OK) {
        err = link_check_peer_identity(link, &hello);
    }
    if (err != ERR_OK) {
        return err;
    }
    uint8_t header[CRYPTO_STREAM_HEADER_BYTES];
    err = crypto_session_derive(link->crypto, hello.key, header);
    if (err != ERR_OK) {
        return err;
    }
    link->state = LINK_AWAIT_STREAM_HEADER;
    return link_queue_frame(link, PROTO_OP_STREAM_HEADER, header, sizeof(header));
}

static ErrCode link_on_stream_header(Link *link, const ProtoFrameHeader *hdr, ByteSlice payload,
                                     const LinkHandlers *handlers) {
    if (hdr->opcode != PROTO_OP_STREAM_HEADER || payload.len != CRYPTO_STREAM_HEADER_BYTES) {
        return ERR_MALFORMED_PACKET;
    }
    ErrCode err = crypto_session_accept_header(link->crypto, payload.ptr);
    if (err != ERR_OK) {
        return err;
    }
    link->state = LINK_SECURE;
    if (handlers->on_secured == NULL) {
        return ERR_OK;
    }
    LinkPeer peer = {0};
    crypto_session_safety_code(link->crypto, peer.safety_code);
    peer.has_identity = link->has_peer_identity;
    memcpy(peer.identity, link->peer_identity, sizeof(peer.identity));
    return handlers->on_secured(handlers->ctx, &peer);
}

static ErrCode link_on_secure_frame(Link *link, const ProtoFrameHeader *hdr, ByteSlice payload,
                                    const LinkHandlers *handlers) {
    size_t plain_len = 0;
    ErrCode err = crypto_session_decrypt(link->crypto, payload, link->plain, sizeof(link->plain),
                                         &plain_len);
    if (err != ERR_OK) {
        return err;
    }
    Packet packet = {0};
    err = proto_packet_decode(bytes_make(link->plain, plain_len), link->inbound, &packet);
    if (err == ERR_OK && hdr->opcode != (uint8_t)packet.type) {
        err = ERR_MALFORMED_PACKET;  // Outer routing opcode must match authenticated packet.
    }
    if (err == ERR_OK) {
        link->last_rx_flags = hdr->flags;
        err = handlers->on_packet(handlers->ctx, &packet);
        link->last_rx_flags = PROTO_FLAG_NONE;
    }
    // An AUTH holds a password or a token: the handler copied what it
    // needs, so scrub the plaintext (and the decoded copy) now.
    if (plain_len > 0 && link->plain[0] == (uint8_t)PACKET_AUTH) {
        crypto_wipe(link->plain, plain_len);
        crypto_wipe(&packet, sizeof(packet));
    }
    return err;
}

static ErrCode link_on_frame(Link *link, const ProtoFrameHeader *hdr, ByteSlice payload,
                             const LinkHandlers *handlers) {
    switch (link->state) {
    case LINK_AWAIT_HELLO:         return link_on_hello(link, hdr, payload);
    case LINK_AWAIT_STREAM_HEADER: return link_on_stream_header(link, hdr, payload, handlers);
    case LINK_SECURE:              return link_on_secure_frame(link, hdr, payload, handlers);
    }
    return ERR_NOT_CONNECTED;
}

// Extracts and handles every complete frame currently in the RX ring buffer.
static ErrCode link_process_rx(Link *link, const LinkHandlers *handlers) {
    ErrCode err = ERR_OK;
    while (err == ERR_OK) {
        ProtoFrameHeader hdr = {0};
        ByteSlice payload = {0};
        bool ready = false;
        err = proto_ringbuf_read_frame(&link->rx, &hdr, link->rx_wrap, sizeof(link->rx_wrap),
                                       &payload, &ready);
        if (err != ERR_OK || !ready) {
            break;
        }
        err = link_on_frame(link, &hdr, payload, handlers);
    }
    return err;
}

// ERR_OK with *out_n == 0: would block. ERR_PEER_CLOSED on EOF.
static ErrCode link_io_recv(Link *link, uint8_t *dst, size_t room, size_t *out_n) {
    *out_n = 0;
    if (link->tls != NULL) {
        return tls_conn_read(link->tls, dst, room, out_n);
    }
    ssize_t n = recv(link->fd, dst, room, 0);
    if (n == 0) {
        return ERR_PEER_CLOSED;
    }
    if (n < 0) {
        bool is_retry = errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        return is_retry ? ERR_OK : ERR_NET;
    }
    *out_n = (size_t)n;
    return ERR_OK;
}

ErrCode link_read(Link *link, const LinkHandlers *handlers) {
    if (link == NULL || handlers == NULL || handlers->on_packet == NULL) {
        return ERR_INVALID_ARG;
    }
    int max_passes = (link->tls != NULL) ? LINK_MAX_READ_PASSES_TLS : LINK_MAX_READ_PASSES_PLAIN;
    // Read directly into contiguous spans of the RX ring buffer (handles the
    // wrap boundary without memmove).
    for (int pass = 0; pass < max_passes; pass++) {
        uint8_t *dst = NULL;
        size_t room = 0;
        ringbuf_write_span(&link->rx, &dst, &room);
        if (room == 0) {
            break;
        }
        size_t n = 0;
        ErrCode err = link_io_recv(link, dst, room, &n);
        if (err == ERR_PEER_CLOSED) {
            return (pass == 0) ? ERR_PEER_CLOSED : link_process_rx(link, handlers);
        }
        if (err != ERR_OK) {
            return err;
        }
        if (n == 0) {
            break;  // Would block.
        }
        ringbuf_commit_write(&link->rx, n);
        err = link_process_rx(link, handlers);
        if (err != ERR_OK) {
            return err;
        }
        if (n < room && link->tls == NULL) {
            break;
        }
    }
    return ERR_OK;
}

// ===========================================================================
// Lifecycle and accessors
// ===========================================================================

static ErrCode link_queue_hello(Link *link) {
    ProtoHello hello = {0};
    crypto_session_public_key(link->crypto, hello.key);
    if (link->identity != NULL) {
        hello.has_identity = true;
        memcpy(hello.identity, link->identity->public_key, sizeof(hello.identity));
        auth_hello_sign(link->identity->secret_key, hello.key, hello.signature);
    }
    uint8_t encoded[PROTO_HUB_HELLO_BYTES];
    size_t hello_len = 0;
    ErrCode err = proto_hello_encode(&hello, encoded, sizeof(encoded), &hello_len);
    if (err != ERR_OK) {
        return err;
    }
    return link_queue_frame(link, PROTO_OP_HELLO, encoded, hello_len);
}

ErrCode link_create(int fd, CryptoRole role, ProtoDirection inbound, const LinkIdentity *identity,
                    size_t tx_capacity, int64_t now_ms, Link **out_link) {
    if (fd < 0 || out_link == NULL || tx_capacity < LINK_MAX_WIRE_PACKET_BYTES) {
        return ERR_INVALID_ARG;
    }
    Link *link = calloc(1, sizeof(*link));
    if (link == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    link->fd = fd;
    link->inbound = inbound;
    link->identity = identity;
    link->state = LINK_AWAIT_HELLO;
    link->handshake_deadline_ms = now_ms + LINK_HANDSHAKE_TIMEOUT_MS;
    ErrCode err = ringbuf_init(&link->rx, LINK_RX_RING_BYTES);
    if (err == ERR_OK) {
        err = ringbuf_init(&link->tx, tx_capacity);
    }
    if (err == ERR_OK) {
        err = crypto_session_create(role, &link->crypto);
    }
    if (err == ERR_OK) {
        err = link_queue_hello(link);
    }
    if (err != ERR_OK) {
        link->fd = -1;  // The caller keeps the fd on failure.
        link_destroy(&link);
        return err;
    }
    *out_link = link;
    return ERR_OK;
}

ErrCode link_attach_tls(Link *link, TlsConn **tls) {
    if (link == NULL || tls == NULL || *tls == NULL || link->tls != NULL) {
        return ERR_INVALID_ARG;
    }
    link->tls = *tls;
    *tls = NULL;
    return ERR_OK;
}

bool link_uses_tls(const Link *link) {
    return link != NULL && link->tls != NULL;
}

bool link_has_buffered_rx(const Link *link) {
    return link != NULL && link->tls != NULL && tls_conn_has_pending(link->tls);
}

bool link_wants_write(const Link *link) {
    if (link == NULL || link->tls == NULL) {
        return false;
    }
    // Only an explicit WANT_WRITE: an unfinished handshake that waits for
    // the peer must not ask for POLLOUT (a writable socket would spin).
    return tls_conn_wants_write(link->tls);
}

void link_destroy(Link **link) {
    if (link == NULL || *link == NULL) {
        return;
    }
    Link *l = *link;
    tls_conn_destroy(&l->tls);  // Before the fd it wraps is closed.
    if (l->fd >= 0) {
        close(l->fd);
        l->fd = -1;
    }
    crypto_session_destroy(&l->crypto);
    ringbuf_destroy(&l->rx);
    ringbuf_destroy(&l->tx);
    free(l);
    *link = NULL;
}

int link_fd(const Link *link) {
    return (link != NULL) ? link->fd : -1;
}

bool link_is_secure(const Link *link) {
    return link->state == LINK_SECURE;
}

bool link_has_pending_tx(const Link *link) {
    return ringbuf_readable(&link->tx) > 0;
}

size_t link_tx_free(const Link *link) {
    return ringbuf_writable(&link->tx);
}

bool link_handshake_expired(const Link *link, int64_t now_ms) {
    return link->state != LINK_SECURE && now_ms >= link->handshake_deadline_ms;
}

int64_t link_handshake_deadline(const Link *link) {
    return link->handshake_deadline_ms;
}

uint8_t link_last_rx_flags(const Link *link) {
    return (link != NULL) ? link->last_rx_flags : PROTO_FLAG_NONE;
}
