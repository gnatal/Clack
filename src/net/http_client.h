#ifndef CLACK_NET_HTTP_CLIENT_H
#define CLACK_NET_HTTP_CLIENT_H

// Small bounded HTTP(S) client shared by link unfurling (Part 12) and the
// auto-updater (Part 22). Blocking with a hard deadline: call it from a
// worker thread, never the UI thread.
//
// Every connection is made to a sockaddr that was checked after DNS
// resolution (no rebinding window). Private, loopback and link-local
// addresses are refused unless the caller opts in for an admin-configured
// mirror. TLS verifies the chain against system roots and the host name.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "net/unfurl.h"

#define HTTP_MAX_HEADER_BYTES 32768u

typedef struct HttpConn HttpConn;

uint64_t http_now_ms(void);

// Connects (and, for https, completes the TLS handshake) before deadline_ms.
// ERR_FORBIDDEN when the host only resolves to refused addresses.
ErrCode http_conn_open(const UnfurlParsedUrl *url, bool allow_private, uint64_t deadline_ms, HttpConn **out_conn);
void http_conn_close(HttpConn **conn);
ErrCode http_conn_write_all(HttpConn *conn, const char *buf, size_t len, uint64_t deadline_ms);
// >0 bytes read, 0 at end of stream, -1 on error or deadline.
long http_conn_read(HttpConn *conn, char *buf, size_t cap, uint64_t deadline_ms);

// Case-insensitive header lookup in a raw header block. Copies at most
// cap - 1 bytes; false when absent.
bool http_find_header(StrSlice headers, const char *name, char *out, size_t cap);
// "HTTP/1.x NNN ..." -> NNN, or 0.
int http_parse_status(StrSlice headers);

// Streams a GET response body to `sink`. Follows up to max_redirects
// redirects, revalidating each hop. With require_https, an http:// hop is
// refused. Uses HTTP/1.0 so the body is never chunked.
typedef ErrCode (*HttpSinkFn)(void *ctx, const uint8_t *data, size_t len);

typedef struct {
    uint64_t max_body_bytes;
    uint32_t timeout_ms;      // Whole request, redirects included.
    uint32_t max_redirects;
    bool require_https;
    bool allow_private;       // Only for a mirror an admin configured.
    const char *accept;       // Accept header value, or NULL.
} HttpGetOptions;

// ERR_TOO_LARGE when the body (or a declared Content-Length) is over the
// cap, ERR_TIMEOUT, ERR_FORBIDDEN, ERR_IO for HTTP errors.
ErrCode http_get(StrSlice url, const HttpGetOptions *opts, HttpSinkFn sink, void *sink_ctx);

#endif
