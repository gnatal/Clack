#ifndef CLACK_NET_UNFURL_H
#define CLACK_NET_UNFURL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define UNFURL_MAX_URL_BYTES    1024u
#define UNFURL_MAX_HOST_BYTES   256u
#define UNFURL_MAX_PATH_BYTES   768u
#define UNFURL_MAX_TITLE_BYTES  192u
#define UNFURL_MAX_DESC_BYTES   320u
#define UNFURL_MAX_SITE_BYTES   96u
#define UNFURL_TIMEOUT_MS       5000u
#define UNFURL_MAX_BODY_BYTES   (2u * 1024u * 1024u)
#define UNFURL_MAX_REDIRECTS    3u

struct sockaddr;

typedef struct {
    bool is_https;
    char host[UNFURL_MAX_HOST_BYTES];
    uint16_t port;
    char path[UNFURL_MAX_PATH_BYTES];
} UnfurlParsedUrl;

typedef struct {
    char title[UNFURL_MAX_TITLE_BYTES];
    char description[UNFURL_MAX_DESC_BYTES];
    char site_name[UNFURL_MAX_SITE_BYTES];
    char image_url[UNFURL_MAX_URL_BYTES];
    bool has_metadata;
} UnfurlMetadata;

typedef struct {
    char url[UNFURL_MAX_URL_BYTES];
    ErrCode status;
    UnfurlMetadata meta;
} UnfurlResult;

typedef void (*UnfurlWakeFn)(void *ctx);
typedef struct UnfurlWorker UnfurlWorker;

bool unfurl_parse_url(StrSlice url, UnfurlParsedUrl *out);

bool unfurl_ipv4_is_public(uint32_t host_order_ip);
bool unfurl_ipv6_is_public(const uint8_t addr[16]);
bool unfurl_sockaddr_is_public(const struct sockaddr *sa);

bool unfurl_parse_og_html(StrSlice html, UnfurlMetadata *out);

ErrCode unfurl_fetch_sync(StrSlice url, UnfurlMetadata *out);

ErrCode unfurl_worker_start(UnfurlWakeFn wake_fn, void *wake_ctx, UnfurlWorker **out_worker);
void unfurl_worker_stop(UnfurlWorker **worker);
bool unfurl_worker_submit(UnfurlWorker *worker, StrSlice url);
bool unfurl_worker_poll(UnfurlWorker *worker, UnfurlResult *out);

#endif
