#ifndef CLACK_NET_TLS_H
#define CLACK_NET_TLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct TlsContext TlsContext;
typedef struct TlsConn TlsConn;

bool tls_is_supported(void);

ErrCode tls_server_context_create(const char *cert_path, const char *key_path, TlsContext **out_ctx);
ErrCode tls_client_context_create(const char *ca_file_or_null, TlsContext **out_ctx);
void tls_context_destroy(TlsContext **ctx);
int64_t tls_context_cert_expiry_unix(const TlsContext *ctx);

struct ssl_ctx_st;
bool tls_use_system_roots(struct ssl_ctx_st *ssl_ctx);

ErrCode tls_conn_create(TlsContext *ctx, int fd, bool is_server, const char *server_name, TlsConn **out_conn);
void tls_conn_destroy(TlsConn **conn);

ErrCode tls_conn_read(TlsConn *conn, uint8_t *buf, size_t cap, size_t *out_len);
ErrCode tls_conn_write(TlsConn *conn, const uint8_t *buf, size_t len, size_t *out_len);
bool tls_conn_has_pending(const TlsConn *conn);
bool tls_conn_wants_write(const TlsConn *conn);
bool tls_conn_handshake_done(const TlsConn *conn);
ErrCode tls_conn_handshake(TlsConn *conn);

#endif
