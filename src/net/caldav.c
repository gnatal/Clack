// Opt-in CalDAV network sync & XML/ICS response parser (Part 20).

#include "net/caldav.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/unicode.h"
#include "net/tls.h"
#include "net/unfurl.h"
#include "platform/plat_net.h"

#if defined(CLACK_HAVE_OPENSSL)
#include <openssl/err.h>
#include <openssl/ssl.h>
#endif

// ===========================================================================
// URL validation (HTTPS only, SSRF-safe)
// ===========================================================================

ErrCode caldav_validate_url(StrSlice url, char out_host[256], uint16_t *out_port,
                            char out_path[512]) {
    if (url.ptr == NULL || url.len == 0 || url.len > CALDAV_MAX_URL_BYTES ||
        out_host == NULL || out_port == NULL || out_path == NULL) {
        return ERR_INVALID_ARG;
    }
    if (!utf8_is_valid(url.ptr, url.len) || str_has_control_chars(url, false)) {
        return ERR_INVALID_ARG;
    }
    if (url.len <= 8u || memcmp(url.ptr, "https://", 8u) != 0) {
        return ERR_FORBIDDEN;  // CalDAV sync requires HTTPS.
    }
    const char *p = url.ptr + 8u;
    const char *end = url.ptr + url.len;
    const char *slash = memchr(p, '/', (size_t)(end - p));
    const char *auth_end = (slash != NULL) ? slash : end;
    if (memchr(p, '@', (size_t)(auth_end - p)) != NULL) {
        return ERR_FORBIDDEN;  // Never accept embedded credentials in URL.
    }
    const char *colon = memchr(p, ':', (size_t)(auth_end - p));
    size_t host_len = (colon != NULL) ? (size_t)(colon - p) : (size_t)(auth_end - p);
    if (host_len == 0 || host_len >= 256u) {
        return ERR_INVALID_ARG;
    }
    uint16_t port = 443u;
    if (colon != NULL) {
        const char *port_p = colon + 1;
        size_t port_len = (size_t)(auth_end - port_p);
        if (port_len == 0 || port_len > 5u) {
            return ERR_INVALID_ARG;
        }
        uint32_t v = 0;
        for (size_t i = 0; i < port_len; i++) {
            if (port_p[i] < '0' || port_p[i] > '9') {
                return ERR_INVALID_ARG;
            }
            v = v * 10u + (uint32_t)(port_p[i] - '0');
        }
        if (v == 0 || v > 65535u) {
            return ERR_INVALID_ARG;
        }
        port = (uint16_t)v;
    }
    memcpy(out_host, p, host_len);
    out_host[host_len] = '\0';
    for (size_t i = 0; i < host_len; i++) {
        char c = out_host[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok) {
            return ERR_INVALID_ARG;
        }
    }
    if (strcmp(out_host, "localhost") == 0 || strcmp(out_host, "127.0.0.1") == 0) {
        return ERR_FORBIDDEN;
    }
    if (slash != NULL) {
        size_t path_len = (size_t)(end - slash);
        if (path_len >= 512u) {
            return ERR_INVALID_ARG;
        }
        memcpy(out_path, slash, path_len);
        out_path[path_len] = '\0';
    } else {
        out_path[0] = '/';
        out_path[1] = '\0';
    }
    *out_port = port;
    return ERR_OK;
}

// ===========================================================================
// XML <calendar-data> extractor & unescaper
// ===========================================================================

static bool match_ci_prefix(const char *s, size_t rem, const char *lit) {
    size_t n = strlen(lit);
    if (rem < n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)lit[i])) {
            return false;
        }
    }
    return true;
}

// Unescapes XML character entities (&lt;, &gt;, &amp;, &quot;, &apos;, &#13;, &#10;)
// and strips CDATA wrappers into `out`.
static size_t xml_unescape(StrSlice raw, char *out, size_t cap) {
    if (cap == 0) {
        return 0;
    }
    const char *s = raw.ptr;
    size_t len = raw.len;
    if (len >= 12u && memcmp(s, "<![CDATA[", 9u) == 0 && memcmp(s + len - 3u, "]]>", 3u) == 0) {
        s += 9u;
        len -= 12u;
        size_t take = (len < cap - 1u) ? len : cap - 1u;
        memcpy(out, s, take);
        out[take] = '\0';
        return take;
    }
    size_t w = 0;
    size_t i = 0;
    while (i < len && w + 1u < cap) {
        if (s[i] == '&') {
            size_t rem = len - i;
            if (rem >= 4u && memcmp(s + i, "&lt;", 4u) == 0) {
                out[w++] = '<'; i += 4u; continue;
            }
            if (rem >= 4u && memcmp(s + i, "&gt;", 4u) == 0) {
                out[w++] = '>'; i += 4u; continue;
            }
            if (rem >= 5u && memcmp(s + i, "&amp;", 5u) == 0) {
                out[w++] = '&'; i += 5u; continue;
            }
            if (rem >= 6u && memcmp(s + i, "&quot;", 6u) == 0) {
                out[w++] = '"'; i += 6u; continue;
            }
            if (rem >= 6u && memcmp(s + i, "&apos;", 6u) == 0) {
                out[w++] = '\''; i += 6u; continue;
            }
            if (rem >= 5u && memcmp(s + i, "&#13;", 5u) == 0) {
                out[w++] = '\r'; i += 5u; continue;
            }
            if (rem >= 5u && memcmp(s + i, "&#10;", 5u) == 0) {
                out[w++] = '\n'; i += 5u; continue;
            }
        }
        out[w++] = s[i++];
    }
    out[w] = '\0';
    return w;
}

static void caldav_sort_events(CalendarSchedule *sched) {
    for (uint32_t i = 1; i < sched->count; i++) {
        CalendarEvent key = sched->events[i];
        uint32_t j = i;
        while (j > 0 && sched->events[j - 1u].start_unix_s > key.start_unix_s) {
            sched->events[j] = sched->events[j - 1u];
            j--;
        }
        sched->events[j] = key;
    }
}

ErrCode caldav_parse_multistatus(StrSlice xml, CalendarSchedule *out_sched) {
    if (out_sched == NULL || xml.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    if (xml.len > CALDAV_MAX_RESPONSE_BYTES) {
        return ERR_TOO_LARGE;
    }
    memset(out_sched, 0, sizeof(*out_sched));
    if (xml.len == 0) {
        return ERR_OK;
    }
    char *ics_buf = malloc(CALENDAR_MAX_ICS_BYTES + 1u);
    if (ics_buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }

    size_t pos = 0;
    while (pos < xml.len && out_sched->count < CALENDAR_MAX_EVENTS) {
        // Find next '<...calendar-data...>' opening tag (namespace-agnostic).
        const char *lt = memchr(xml.ptr + pos, '<', xml.len - pos);
        if (lt == NULL) {
            break;
        }
        size_t tag_start = (size_t)(lt - xml.ptr);
        const char *gt = memchr(xml.ptr + tag_start, '>', xml.len - tag_start);
        if (gt == NULL) {
            break;
        }
        size_t tag_end = (size_t)(gt - xml.ptr);
        pos = tag_end + 1u;

        // Check if tag name ends with "calendar-data" (e.g. C:calendar-data, calendar-data).
        bool is_open = false;
        if (tag_end > tag_start + 1u && xml.ptr[tag_start + 1u] != '/' && xml.ptr[tag_end - 1u] != '/') {
            size_t name_start = tag_start + 1u;
            size_t name_end = name_start;
            while (name_end < tag_end && xml.ptr[name_end] != ' ' && xml.ptr[name_end] != '\t' &&
                   xml.ptr[name_end] != '\r' && xml.ptr[name_end] != '\n') {
                name_end++;
            }
            const char *colon = memchr(xml.ptr + name_start, ':', name_end - name_start);
            size_t local_start = (colon != NULL) ? (size_t)(colon - xml.ptr) + 1u : name_start;
            size_t local_len = name_end - local_start;
            if (local_len == 13u && match_ci_prefix(xml.ptr + local_start, local_len, "calendar-data")) {
                is_open = true;
            }
        }
        if (!is_open) {
            continue;
        }

        // Find matching closing '</...calendar-data>'.
        size_t body_start = pos;
        size_t body_end = xml.len;
        size_t scan = body_start;
        while (scan < xml.len) {
            const char *clt = memchr(xml.ptr + scan, '<', xml.len - scan);
            if (clt == NULL) {
                break;
            }
            size_t cpos = (size_t)(clt - xml.ptr);
            if (cpos + 15u <= xml.len && xml.ptr[cpos + 1u] == '/') {
                const char *cgt = memchr(xml.ptr + cpos, '>', xml.len - cpos);
                if (cgt != NULL) {
                    size_t cend = (size_t)(cgt - xml.ptr);
                    const char *ccol = memchr(xml.ptr + cpos + 2u, ':', cend - (cpos + 2u));
                    size_t cloc = (ccol != NULL) ? (size_t)(ccol - xml.ptr) + 1u : cpos + 2u;
                    if (cend - cloc == 13u && match_ci_prefix(xml.ptr + cloc, 13u, "calendar-data")) {
                        body_end = cpos;
                        pos = cend + 1u;
                        break;
                    }
                }
            }
            scan = cpos + 1u;
        }
        if (body_end <= body_start) {
            continue;
        }
        size_t ics_len = xml_unescape(str_make(xml.ptr + body_start, body_end - body_start),
                                      ics_buf, CALENDAR_MAX_ICS_BYTES + 1u);
        CalendarSchedule part = {0};
        if (ics_len > 0 && calendar_parse_ics(str_make(ics_buf, ics_len), &part) == ERR_OK) {
            for (uint32_t i = 0; i < part.count && out_sched->count < CALENDAR_MAX_EVENTS; i++) {
                out_sched->events[out_sched->count++] = part.events[i];
            }
        }
    }
    free(ics_buf);
    caldav_sort_events(out_sched);
    return ERR_OK;
}

// ===========================================================================
// Network REPORT sync (TLS 1.3 via OpenSSL)
// ===========================================================================

#if defined(CLACK_HAVE_OPENSSL)
static size_t base64_encode(const uint8_t *in, size_t len, char *out, size_t cap) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t w = 0;
    for (size_t i = 0; i < len && w + 4u < cap; i += 3u) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1u < len) { v |= (uint32_t)in[i + 1u] << 8; }
        if (i + 2u < len) { v |= (uint32_t)in[i + 2u]; }
        out[w++] = tbl[(v >> 18) & 0x3Fu];
        out[w++] = tbl[(v >> 12) & 0x3Fu];
        out[w++] = (i + 1u < len) ? tbl[(v >> 6) & 0x3Fu] : '=';
        out[w++] = (i + 2u < len) ? tbl[v & 0x3Fu] : '=';
    }
    if (w < cap) {
        out[w] = '\0';
    }
    return w;
}
#endif

ErrCode caldav_sync(const CaldavConfig *cfg, CalendarSchedule *out_sched) {
    if (cfg == NULL || out_sched == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out_sched, 0, sizeof(*out_sched));
    char host[256] = {0};
    char path[512] = {0};
    uint16_t port = 443u;
    ErrCode err = caldav_validate_url(cfg->url, host, &port, path);
    if (err != ERR_OK) {
        return err;
    }
#if !defined(CLACK_HAVE_OPENSSL)
    return ERR_UNAVAILABLE;
#else
    char port_str[8];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || res == NULL) {
        return ERR_IO;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        if (!unfurl_sockaddr_is_public(ai->ai_addr)) {
            freeaddrinfo(res);
            return ERR_FORBIDDEN;  // SSRF guard: resolved to private/loopback IP.
        }
        fd = plat_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd >= 0 && plat_connect(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen) == 0) {
            break;
        }
        if (fd >= 0) {
            plat_socket_close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if (fd < 0) {
        return ERR_IO;
    }

    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (ctx == NULL || !tls_use_system_roots(ctx)) {
        if (ctx != NULL) { SSL_CTX_free(ctx); }
        plat_socket_close(fd);
        return ERR_CRYPTO;
    }
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    SSL *ssl = SSL_new(ctx);
    if (ssl == NULL) {
        SSL_CTX_free(ctx);
        plat_socket_close(fd);
        return ERR_OUT_OF_MEMORY;
    }
    (void)SSL_set_tlsext_host_name(ssl, host);
    (void)X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl), host, 0);
    SSL_set_fd(ssl, fd);
    if (SSL_connect(ssl) != 1) {
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        plat_socket_close(fd);
        return ERR_CRYPTO;
    }

    static const char report_body[] =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<C:calendar-query xmlns:D=\"DAV:\" xmlns:C=\"urn:ietf:params:xml:ns:caldav\">"
        "<D:prop><D:getetag/><C:calendar-data/></D:prop>"
        "<C:filter><C:comp-filter name=\"VCALENDAR\"><C:comp-filter name=\"VEVENT\"/></C:comp-filter></C:filter>"
        "</C:calendar-query>";

    char auth_hdr[512] = {0};
    if (cfg->username.len > 0 && cfg->username.len + cfg->password.len + 2u < 256u) {
        char creds[256];
        int clen = snprintf(creds, sizeof(creds), "%.*s:%.*s",
                            (int)cfg->username.len, cfg->username.ptr,
                            (int)cfg->password.len, cfg->password.ptr);
        char b64[384] = {0};
        if (clen > 0 && (size_t)clen < sizeof(creds)) {
            base64_encode((const uint8_t *)creds, (size_t)clen, b64, sizeof(b64));
            snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Basic %s\r\n", b64);
        }
        memset(creds, 0, sizeof(creds));
    }

    char req[2048];
    int req_len = snprintf(req, sizeof(req),
                           "REPORT %s HTTP/1.1\r\n"
                           "Host: %s\r\n"
                           "Depth: 1\r\n"
                           "Content-Type: application/xml; charset=utf-8\r\n"
                           "%s"
                           "Content-Length: %zu\r\n"
                           "Connection: close\r\n\r\n"
                           "%s",
                           path, host, auth_hdr, sizeof(report_body) - 1u, report_body);
    memset(auth_hdr, 0, sizeof(auth_hdr));
    if (req_len <= 0 || (size_t)req_len >= sizeof(req) || SSL_write(ssl, req, req_len) <= 0) {
        SSL_shutdown(ssl);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        plat_socket_close(fd);
        return ERR_IO;
    }

    char *resp = malloc(CALDAV_MAX_RESPONSE_BYTES + 1u);
    if (resp == NULL) {
        SSL_shutdown(ssl);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        plat_socket_close(fd);
        return ERR_OUT_OF_MEMORY;
    }
    size_t total = 0;
    while (total < CALDAV_MAX_RESPONSE_BYTES) {
        int r = SSL_read(ssl, resp + total, (int)(CALDAV_MAX_RESPONSE_BYTES - total));
        if (r <= 0) {
            break;
        }
        total += (size_t)r;
    }
    resp[total] = '\0';
    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    plat_socket_close(fd);

    const char *body = strstr(resp, "\r\n\r\n");
    if (body == NULL) {
        free(resp);
        return ERR_MALFORMED_PACKET;
    }
    body += 4;
    size_t body_len = total - (size_t)(body - resp);
    err = caldav_parse_multistatus(str_make(body, body_len), out_sched);
    free(resp);
    return err;
#endif
}
