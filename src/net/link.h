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

#define LINK_MAX_WIRE_PACKET_BYTES \
    (PROTO_FRAME_HEADER_BYTES + PROTO_MAX_PACKET_BYTES + CRYPTO_STREAM_ABYTES)
#define LINK_HANDSHAKE_TIMEOUT_MS 10000

typedef struct Link Link;

typedef struct {
    uint8_t public_key[AUTH_IDENTITY_PUBLIC_BYTES];
    uint8_t secret_key[AUTH_IDENTITY_SECRET_BYTES];
} LinkIdentity;

typedef struct {
    char safety_code[CRYPTO_SAFETY_CODE_CHARS];
    bool has_identity;
    uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES];
} LinkPeer;

typedef struct {
    ErrCode (*on_secured)(void *ctx, const LinkPeer *peer);
    ErrCode (*on_packet)(void *ctx, const Packet *packet);
    void *ctx;
} LinkHandlers;

ErrCode link_create(int fd, CryptoRole role, ProtoDirection inbound, const LinkIdentity *identity,
                    size_t tx_capacity, int64_t now_ms, Link **out_link);
void link_destroy(Link **link);
ErrCode link_attach_tls(Link *link, TlsConn **tls);
bool link_uses_tls(const Link *link);
bool link_has_buffered_rx(const Link *link);
bool link_wants_write(const Link *link);

int link_fd(const Link *link);
bool link_is_secure(const Link *link);
bool link_has_pending_tx(const Link *link);
size_t link_tx_free(const Link *link);
bool link_handshake_expired(const Link *link, int64_t now_ms);
int64_t link_handshake_deadline(const Link *link);

ErrCode link_read(Link *link, const LinkHandlers *handlers);
ErrCode link_flush(Link *link);
ErrCode link_send_packet(Link *link, const Packet *packet);
ErrCode link_send_raw_frame(Link *link, const ProtoFrameHeader *hdr, ByteSlice encoded_payload);
uint8_t link_last_rx_flags(const Link *link);

ErrCode link_configure_socket(int fd);
bool link_socket_has_nodelay(int fd);
ErrCode link_set_nonblocking(int fd);
int64_t link_now_ms(void);

#endif
