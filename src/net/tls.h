#ifndef CLACK_NET_TLS_H
#define CLACK_NET_TLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Optional native TLS 1.3 under Clack's own handshake (Part 13).
//
// TLS here is an outer transport layer only: it lets a hub sit directly on
// the internet next to HTTPS-style tooling (Let's Encrypt certificates,
// firewalls that expect TLS) or behind a TLS-terminating proxy. It never
// replaces the inner Noise-style X25519 + Ed25519 hub-pinning handshake
// (net/link.c), so a client still refuses a hub whose identity key changed
// even when the certificate is valid, and the hub still never sees message
// plaintext.
//
// Built on OpenSSL when CMake found it (CLACK_HAVE_OPENSSL). Without it,
// tls_is_supported() is false and every constructor returns ERR_UNAVAILABLE.
//
// Threading: a TlsContext may be shared by connections on one thread; each
// TlsConn belongs to the single thread that polls its socket.

typedef struct TlsContext TlsContext;
typedef struct TlsConn TlsConn;

bool tls_is_supported(void);

// Server: TLS 1.3 only, certificate chain + private key in PEM files.
// ERR_CONFIG when the files are missing, unreadable or do not match.
ErrCode tls_server_context_create(const char *cert_path, const char *key_path, TlsContext **out_ctx);
// Client: TLS 1.3 only. Verifies the certificate chain and the host name
// against the system roots, or only against `ca_file` when it is non-NULL
// (a private CA or a self-signed hub certificate).
ErrCode tls_client_context_create(const char *ca_file_or_null, TlsContext **out_ctx);
void tls_context_destroy(TlsContext **ctx);

// Part 17: trusts the operating system's root certificates in a raw OpenSSL
// context (OpenSSL's default paths, plus the Windows certificate store on
// Windows, where a portable build has no OpenSSL certificate directory).
// For the HTTPS clients (unfurl, translate) that build their own SSL_CTX.
struct ssl_ctx_st;
bool tls_use_system_roots(struct ssl_ctx_st *ssl_ctx);

// Wraps a connected, non-blocking socket. The fd stays owned by the caller
// (the Link); tls_conn_destroy never closes it. `server_name` (client only)
// is checked against the certificate and sent as SNI; it may be a DNS name
// or an IPv4/IPv6 literal.
ErrCode tls_conn_create(TlsContext *ctx, int fd, bool is_server, const char *server_name, TlsConn **out_conn);
void tls_conn_destroy(TlsConn **conn);

// Non-blocking I/O. ERR_OK with *out_len == 0 means "would block": poll and
// try again. ERR_PEER_CLOSED on a clean or abrupt close; ERR_CRYPTO on a
// handshake or record failure (bad certificate, wrong protocol, tampering).
ErrCode tls_conn_read(TlsConn *conn, uint8_t *buf, size_t cap, size_t *out_len);
ErrCode tls_conn_write(TlsConn *conn, const uint8_t *buf, size_t len, size_t *out_len);
// Decrypted bytes OpenSSL already holds: poll() will not report them, so the
// owner must read again without waiting.
bool tls_conn_has_pending(const TlsConn *conn);
// The last call stopped because TLS needs to write (handshake or alert).
bool tls_conn_wants_write(const TlsConn *conn);
bool tls_conn_handshake_done(const TlsConn *conn);
// Advances an unfinished handshake (e.g. when the socket became writable but
// no application data is queued). Same return contract as tls_conn_read.
ErrCode tls_conn_handshake(TlsConn *conn);

#endif
