#ifndef CLACK_NET_LINK_H
#define CLACK_NET_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "net/protocol.h"
#include "net/tls.h"

// One encrypted, framed connection over a connected, non-blocking TCP socket.
// Shared by the client transport and the hub server, so both ends run the
// exact same handshake, framing and validation code.
//
// Not thread-safe: a Link belongs to the single thread that polls its socket.
//
// Memory: the receive buffer is fixed at one maximum frame (a peer cannot
// make us allocate by lying about lengths). The transmit buffer size is
// chosen by the owner; link_send_packet fails with ERR_BUFFER_TOO_SMALL when
// it is full, and the owner decides what back-pressure means.

// Worst-case bytes one encrypted packet occupies in the transmit buffer.
#define LINK_MAX_WIRE_PACKET_BYTES \
    (PROTO_FRAME_HEADER_BYTES + PROTO_MAX_PACKET_BYTES + CRYPTO_STREAM_ABYTES)
#define LINK_HANDSHAKE_TIMEOUT_MS 10000

typedef struct Link Link;

// The hub's long-term signing key (Part 5). The hub signs its ephemeral
// key-exchange key with it in every hello; clients verify that signature
// before the handshake goes on, and pin the key (see transport.c).
typedef struct {
    uint8_t public_key[AUTH_IDENTITY_PUBLIC_BYTES];
    uint8_t secret_key[AUTH_IDENTITY_SECRET_BYTES];  // SECRET.
} LinkIdentity;

// What the handshake established about the peer.
typedef struct {
    char safety_code[CRYPTO_SAFETY_CODE_CHARS];
    // Set on client links: the hub's identity, already proven by signature.
    bool has_identity;
    uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES];
} LinkPeer;

typedef struct {
    // Handshake finished; packets may be sent from here on. A non-OK return
    // closes the link with that reason (e.g. the identity is not the pinned one).
    ErrCode (*on_secured)(void *ctx, const LinkPeer *peer);
    // One decoded packet. Slices inside are only valid during the call.
    // A non-OK return closes the link with that reason.
    ErrCode (*on_packet)(void *ctx, const Packet *packet);
    void *ctx;
} LinkHandlers;

// Takes ownership of fd (closed by link_destroy). `inbound` is the direction
// of packets this end receives. Queues our HELLO immediately.
//
// The hub passes its identity (borrowed: it must outlive the link) and its
// hello is signed. Clients pass NULL and then require a valid signed hello.
ErrCode link_create(int fd, CryptoRole role, ProtoDirection inbound, const LinkIdentity *identity,
                    size_t tx_capacity, int64_t now_ms, Link **out_link);
void link_destroy(Link **link);
// Part 13: runs the link over TLS 1.3 (the Clack handshake then happens
// inside it). Call right after link_create, before any read or flush.
// Takes ownership of *tls (destroyed with the link) and sets it to NULL.
ErrCode link_attach_tls(Link *link, TlsConn **tls);
bool link_uses_tls(const Link *link);
// TLS already decrypted bytes the socket will not signal again: read now.
bool link_has_buffered_rx(const Link *link);
// TLS needs the socket writable to make progress even with no queued data.
bool link_wants_write(const Link *link);

int link_fd(const Link *link);
bool link_is_secure(const Link *link);
bool link_has_pending_tx(const Link *link);
size_t link_tx_free(const Link *link);
// True while the handshake is unfinished past its deadline.
bool link_handshake_expired(const Link *link, int64_t now_ms);
int64_t link_handshake_deadline(const Link *link);

// Reads what the socket has and dispatches every complete frame.
// Returns ERR_PEER_CLOSED on EOF, or the first protocol/handler error.
ErrCode link_read(Link *link, const LinkHandlers *handlers);
// Writes as much buffered data as the socket accepts.
ErrCode link_flush(Link *link);
// Encrypts and queues one packet. Requires a secure link.
ErrCode link_send_packet(Link *link, const Packet *packet);
// Zero-copy fan-out / mmap scrollback fast path (Part 8): encrypts and queues
// an already-encoded packet payload directly into the TX ring buffer without
// re-encoding or heap allocation. `hdr` supplies opcode, flags, channel_id,
// and message_id; payload_len is filled with the encrypted wire length.
ErrCode link_send_raw_frame(Link *link, const ProtoFrameHeader *hdr, ByteSlice encoded_payload);
// Outer ProtoFrameFlags of the frame currently being dispatched to on_packet.
uint8_t link_last_rx_flags(const Link *link);

// Shared socket helpers (non-blocking + close-on-exec, no SIGPIPE, no Nagle).
ErrCode link_configure_socket(int fd);
bool link_socket_has_nodelay(int fd);
ErrCode link_set_nonblocking(int fd);
int64_t link_now_ms(void);  // Monotonic clock.

#endif
