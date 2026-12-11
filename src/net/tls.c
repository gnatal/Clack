// Thin, non-blocking TLS 1.3 wrapper over OpenSSL (see tls.h). No custom
// crypto: OpenSSL does the handshake, records and certificate checks.

#include "net/tls.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"

#ifdef CLACK_HAVE_OPENSSL

#include <limits.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include "platform/plat_net.h"

struct TlsContext {
    SSL_CTX *ctx;
    bool is_server;
};

struct TlsConn {
    SSL *ssl;
    bool wants_write;
};

bool tls_use_system_roots(struct ssl_ctx_st *ssl_ctx) {
    if (ssl_ctx == NULL) {
        return false;
    }
    bool is_ok = SSL_CTX_set_default_verify_paths(ssl_ctx) == 1;
#if defined(_WIN32) && OPENSSL_VERSION_NUMBER >= 0x30200000L
    // OpenSSL 3.2+ reads the Windows "ROOT" store through this URI.
    is_ok = SSL_CTX_load_verify_store(ssl_ctx, "org.openssl.winstore:") == 1 || is_ok;
#endif
    return is_ok;
}

bool tls_is_supported(void) {
    return true;
}

// Logs and clears OpenSSL's per-thread error queue (never secrets: OpenSSL
// error strings carry reason codes and file names only).
static void tls_log_errors(const char *what) {
    unsigned long code = ERR_get_error();
    if (code == 0) {
        LOG_WARN("tls: %s failed", what);
        return;
    }
    char text[256];
    ERR_error_string_n(code, text, sizeof(text));
    LOG_WARN("tls: %s failed: %s", what, text);
    ERR_clear_error();
}

static SSL_CTX *tls_new_ctx(const SSL_METHOD *method) {
    SSL_CTX *ctx = SSL_CTX_new(method);
    if (ctx == NULL) {
        return NULL;
    }
    // TLS 1.3 only: no downgrade to legacy suites, no renegotiation.
    if (SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION) != 1) {
        SSL_CTX_free(ctx);
        return NULL;
    }
    // The link's TX ring hands OpenSSL spans that move between retries.
    SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    // Session tickets would add state for no benefit (one long-lived link).
    SSL_CTX_set_num_tickets(ctx, 0);
    return ctx;
}

ErrCode tls_server_context_create(const char *cert_path, const char *key_path, TlsContext **out_ctx) {
    if (cert_path == NULL || key_path == NULL || out_ctx == NULL || cert_path[0] == '\0' ||
        key_path[0] == '\0') {
        return ERR_INVALID_ARG;
    }
    TlsContext *tc = calloc(1, sizeof(*tc));
    if (tc == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    tc->is_server = true;
    tc->ctx = tls_new_ctx(TLS_server_method());
    ErrCode err = (tc->ctx != NULL) ? ERR_OK : ERR_CRYPTO;
    if (err == ERR_OK && (SSL_CTX_use_certificate_chain_file(tc->ctx, cert_path) != 1 ||
                          SSL_CTX_use_PrivateKey_file(tc->ctx, key_path, SSL_FILETYPE_PEM) != 1 ||
                          SSL_CTX_check_private_key(tc->ctx) != 1)) {
        tls_log_errors("loading the certificate or key");
        err = ERR_CONFIG;
    }
    if (err != ERR_OK) {
        tls_context_destroy(&tc);
        return err;
    }
    *out_ctx = tc;
    return ERR_OK;
}

ErrCode tls_client_context_create(const char *ca_file_or_null, TlsContext **out_ctx) {
    if (out_ctx == NULL) {
        return ERR_INVALID_ARG;
    }
    TlsContext *tc = calloc(1, sizeof(*tc));
    if (tc == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    tc->ctx = tls_new_ctx(TLS_client_method());
    ErrCode err = (tc->ctx != NULL) ? ERR_OK : ERR_CRYPTO;
    if (err == ERR_OK) {
        int rc = (ca_file_or_null != NULL && ca_file_or_null[0] != '\0')
                     ? SSL_CTX_load_verify_locations(tc->ctx, ca_file_or_null, NULL)
                     : (tls_use_system_roots(tc->ctx) ? 1 : 0);
        if (rc != 1) {
            tls_log_errors("loading trusted certificates");
            err = ERR_CONFIG;
        }
    }
    if (err == ERR_OK) {
        SSL_CTX_set_verify(tc->ctx, SSL_VERIFY_PEER, NULL);
    }
    if (err != ERR_OK) {
        tls_context_destroy(&tc);
        return err;
    }
    *out_ctx = tc;
    return ERR_OK;
}

void tls_context_destroy(TlsContext **ctx) {
    if (ctx == NULL || *ctx == NULL) {
        return;
    }
    // Connections hold their own reference (SSL_new), so they outlive this.
    SSL_CTX_free((*ctx)->ctx);
    free(*ctx);
    *ctx = NULL;
}

// Client: SNI plus host-name (or IP-literal) verification.
static bool tls_set_peer_name(SSL *ssl, const char *server_name) {
    X509_VERIFY_PARAM *param = SSL_get0_param(ssl);
    unsigned char addr[16];
    bool is_ip = inet_pton(AF_INET, server_name, addr) == 1 || inet_pton(AF_INET6, server_name, addr) == 1;
    if (is_ip) {
        return X509_VERIFY_PARAM_set1_ip_asc(param, server_name) == 1;
    }
    if (SSL_set_tlsext_host_name(ssl, server_name) != 1) {
        return false;
    }
    X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    return X509_VERIFY_PARAM_set1_host(param, server_name, 0) == 1;
}

ErrCode tls_conn_create(TlsContext *ctx, int fd, bool is_server, const char *server_name, TlsConn **out_conn) {
    if (ctx == NULL || fd < 0 || out_conn == NULL || is_server != ctx->is_server ||
        (!is_server && (server_name == NULL || server_name[0] == '\0'))) {
        return ERR_INVALID_ARG;
    }
    TlsConn *conn = calloc(1, sizeof(*conn));
    if (conn == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    conn->ssl = SSL_new(ctx->ctx);
    bool is_ok = conn->ssl != NULL && SSL_set_fd(conn->ssl, fd) == 1;
    if (is_ok && !is_server) {
        is_ok = tls_set_peer_name(conn->ssl, server_name);
    }
    if (!is_ok) {
        tls_log_errors("starting a connection");
        tls_conn_destroy(&conn);
        return ERR_CRYPTO;
    }
    if (is_server) {
        SSL_set_accept_state(conn->ssl);
    } else {
        SSL_set_connect_state(conn->ssl);
    }
    *out_conn = conn;
    return ERR_OK;
}

void tls_conn_destroy(TlsConn **conn) {
    if (conn == NULL || *conn == NULL) {
        return;
    }
    if ((*conn)->ssl != NULL) {
        SSL_free((*conn)->ssl);  // Does not close the fd (owned by the Link).
    }
    free(*conn);
    *conn = NULL;
}

// Maps an SSL_read/SSL_write result to the tls.h contract.
static ErrCode tls_map_result(TlsConn *conn, int rc, size_t *out_len, const char *what) {
    if (rc > 0) {
        *out_len = (size_t)rc;
        return ERR_OK;
    }
    *out_len = 0;
    int ssl_err = SSL_get_error(conn->ssl, rc);
    switch (ssl_err) {
    case SSL_ERROR_WANT_READ:
        return ERR_OK;
    case SSL_ERROR_WANT_WRITE:
        conn->wants_write = true;
        return ERR_OK;
    case SSL_ERROR_ZERO_RETURN:
        return ERR_PEER_CLOSED;
    case SSL_ERROR_SYSCALL:
        ERR_clear_error();
        return ERR_PEER_CLOSED;  // Abrupt EOF or a reset connection.
    default:
        tls_log_errors(what);
        return ERR_CRYPTO;
    }
}

static int tls_clamp_len(size_t len) {
    return (len > (size_t)INT_MAX) ? INT_MAX : (int)len;
}

ErrCode tls_conn_read(TlsConn *conn, uint8_t *buf, size_t cap, size_t *out_len) {
    if (conn == NULL || buf == NULL || out_len == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    conn->wants_write = false;
    ERR_clear_error();
    int rc = SSL_read(conn->ssl, buf, tls_clamp_len(cap));
    return tls_map_result(conn, rc, out_len, "read");
}

ErrCode tls_conn_write(TlsConn *conn, const uint8_t *buf, size_t len, size_t *out_len) {
    if (conn == NULL || buf == NULL || out_len == NULL || len == 0) {
        return ERR_INVALID_ARG;
    }
    conn->wants_write = false;
    ERR_clear_error();
    int rc = SSL_write(conn->ssl, buf, tls_clamp_len(len));
    return tls_map_result(conn, rc, out_len, "write");
}

bool tls_conn_has_pending(const TlsConn *conn) {
    return conn != NULL && SSL_pending(conn->ssl) > 0;
}

bool tls_conn_wants_write(const TlsConn *conn) {
    return conn != NULL && conn->wants_write;
}

bool tls_conn_handshake_done(const TlsConn *conn) {
    return conn != NULL && SSL_is_init_finished(conn->ssl) == 1;
}

ErrCode tls_conn_handshake(TlsConn *conn) {
    if (conn == NULL) {
        return ERR_INVALID_ARG;
    }
    if (SSL_is_init_finished(conn->ssl) == 1) {
        return ERR_OK;
    }
    conn->wants_write = false;
    ERR_clear_error();
    int rc = SSL_do_handshake(conn->ssl);
    size_t ignored = 0;
    return (rc == 1) ? ERR_OK : tls_map_result(conn, rc, &ignored, "handshake");
}

#else  // !CLACK_HAVE_OPENSSL

bool tls_is_supported(void) {
    return false;
}

bool tls_use_system_roots(struct ssl_ctx_st *ssl_ctx) {
    (void)ssl_ctx;
    return false;
}

ErrCode tls_server_context_create(const char *cert_path, const char *key_path, TlsContext **out_ctx) {
    (void)cert_path;
    (void)key_path;
    (void)out_ctx;
    return ERR_UNAVAILABLE;
}

ErrCode tls_client_context_create(const char *ca_file_or_null, TlsContext **out_ctx) {
    (void)ca_file_or_null;
    (void)out_ctx;
    return ERR_UNAVAILABLE;
}

void tls_context_destroy(TlsContext **ctx) {
    (void)ctx;
}

ErrCode tls_conn_create(TlsContext *ctx, int fd, bool is_server, const char *server_name, TlsConn **out_conn) {
    (void)ctx;
    (void)fd;
    (void)is_server;
    (void)server_name;
    (void)out_conn;
    return ERR_UNAVAILABLE;
}

void tls_conn_destroy(TlsConn **conn) {
    (void)conn;
}

ErrCode tls_conn_read(TlsConn *conn, uint8_t *buf, size_t cap, size_t *out_len) {
    (void)conn;
    (void)buf;
    (void)cap;
    (void)out_len;
    return ERR_UNAVAILABLE;
}

ErrCode tls_conn_write(TlsConn *conn, const uint8_t *buf, size_t len, size_t *out_len) {
    (void)conn;
    (void)buf;
    (void)len;
    (void)out_len;
    return ERR_UNAVAILABLE;
}

bool tls_conn_has_pending(const TlsConn *conn) {
    (void)conn;
    return false;
}

bool tls_conn_wants_write(const TlsConn *conn) {
    (void)conn;
    return false;
}

bool tls_conn_handshake_done(const TlsConn *conn) {
    (void)conn;
    return false;
}

ErrCode tls_conn_handshake(TlsConn *conn) {
    (void)conn;
    return ERR_UNAVAILABLE;
}

#endif
