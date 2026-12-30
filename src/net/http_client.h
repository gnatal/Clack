#ifndef CLACK_NET_HTTP_CLIENT_H
#define CLACK_NET_HTTP_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "net/unfurl.h"

#define HTTP_MAX_HEADER_BYTES 32768u

typedef struct HttpConn HttpConn;

uint64_t http_now_ms(void);

ErrCode http_conn_open(const UnfurlParsedUrl *url, bool allow_private, uint64_t deadline_ms, HttpConn **out_conn);
void http_conn_close(HttpConn **conn);
ErrCode http_conn_write_all(HttpConn *conn, const char *buf, size_t len, uint64_t deadline_ms);
long http_conn_read(HttpConn *conn, char *buf, size_t cap, uint64_t deadline_ms);

bool http_find_header(StrSlice headers, const char *name, char *out, size_t cap);
int http_parse_status(StrSlice headers);

typedef ErrCode (*HttpSinkFn)(void *ctx, const uint8_t *data, size_t len);

typedef struct {
    uint64_t max_body_bytes;
    uint32_t timeout_ms;
    uint32_t max_redirects;
    bool require_https;
    bool allow_private;
    const char *accept;
} HttpGetOptions;

ErrCode http_get(StrSlice url, const HttpGetOptions *opts, HttpSinkFn sink, void *sink_ctx);
ErrCode http_post_form(StrSlice url, StrSlice form, const HttpGetOptions *opts, HttpSinkFn sink, void *sink_ctx);

#endif
