#ifndef CLACK_NET_UNFURL_H
#define CLACK_NET_UNFURL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Opt-in, client-side, privacy-preserving OpenGraph link unfurler (Part 12).
// Never runs on the hub. When enabled by the user in Settings, a background
// worker fetches HTML metadata directly from the client device with:
//   * 5 second total timeout
//   * 2 MiB maximum response body size
//   * No cookies, no credentials, no Referer header
//   * Maximum 3 HTTP redirects (re-validated at every hop)
//   * Strict SSRF protection: every resolved IP (IPv4 & IPv6) is checked
//     against loopback, RFC1918, link-local, CGNAT, ULA, multicast, reserved,
//     and IPv4-mapped private ranges before connecting directly to the
//     validated sockaddr (preventing DNS rebinding).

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
    char path[UNFURL_MAX_PATH_BYTES];  // Starts with '/', includes query, excludes fragment.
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

// Pure URL parser: allows only http:// and https://, rejects userinfo (@),
// control characters, invalid hosts, and oversized URLs.
bool unfurl_parse_url(StrSlice url, UnfurlParsedUrl *out);

// SSRF IP validation (pure functions, unit-tested).
// `host_order_ip` is an IPv4 address in host byte order (e.g. 0x7F000001 for 127.0.0.1).
bool unfurl_ipv4_is_public(uint32_t host_order_ip);
bool unfurl_ipv6_is_public(const uint8_t addr[16]);
bool unfurl_sockaddr_is_public(const struct sockaddr *sa);

// Pure OpenGraph / <title> HTML parser. Extracts og:title, og:description,
// og:site_name, og:image (validated http/https), falling back to <title>.
// Decodes common HTML entities and strips control/bidi characters.
bool unfurl_parse_og_html(StrSlice html, UnfurlMetadata *out);

// Synchronous SSRF-safe fetch (primarily for worker thread and tests).
ErrCode unfurl_fetch_sync(StrSlice url, UnfurlMetadata *out);

// Asynchronous background unfurl worker (UI thread submits & polls non-blockingly).
ErrCode unfurl_worker_start(UnfurlWakeFn wake_fn, void *wake_ctx, UnfurlWorker **out_worker);
void unfurl_worker_stop(UnfurlWorker **worker);
bool unfurl_worker_submit(UnfurlWorker *worker, StrSlice url);
bool unfurl_worker_poll(UnfurlWorker *worker, UnfurlResult *out);

#endif
