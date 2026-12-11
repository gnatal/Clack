#include "net/unfurl.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef CLACK_HAVE_OPENSSL
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

#include "core/queue.h"
#include "core/unicode.h"
#include "net/tls.h"
#include "platform/plat_net.h"

#define UNFURL_QUEUE_CAP        64u
#define UNFURL_MAX_HEADER_BYTES 32768u

// ===========================================================================
// URL parsing
// ===========================================================================

static char unfurl_ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool unfurl_ci_prefix(const char *s, size_t len, const char *lit) {
    size_t n = strlen(lit);
    if (len < n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (unfurl_ascii_lower(s[i]) != unfurl_ascii_lower(lit[i])) {
            return false;
        }
    }
    return true;
}

static bool unfurl_ci_equals(StrSlice a, const char *lit) {
    size_t n = strlen(lit);
    if (a.len != n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (unfurl_ascii_lower(a.ptr[i]) != unfurl_ascii_lower(lit[i])) {
            return false;
        }
    }
    return true;
}

bool unfurl_parse_url(StrSlice url, UnfurlParsedUrl *out) {
    if (out == NULL || url.ptr == NULL || url.len == 0 || url.len >= UNFURL_MAX_URL_BYTES) {
        return false;
    }
    if (!utf8_is_valid(url.ptr, url.len)) {
        return false;
    }
    for (size_t i = 0; i < url.len; i++) {
        unsigned char c = (unsigned char)url.ptr[i];
        if (c <= 0x20u || c == 0x7Fu) {
            return false;
        }
    }

    memset(out, 0, sizeof(*out));
    size_t pos = 0;
    if (unfurl_ci_prefix(url.ptr, url.len, "https://")) {
        out->is_https = true;
        out->port = 443u;
        pos = 8u;
    } else if (unfurl_ci_prefix(url.ptr, url.len, "http://")) {
        out->is_https = false;
        out->port = 80u;
        pos = 7u;
    } else {
        return false;
    }

    // Authority runs until '/', '?', '#', or end.
    size_t auth_start = pos;
    while (pos < url.len && url.ptr[pos] != '/' && url.ptr[pos] != '?' && url.ptr[pos] != '#') {
        if (url.ptr[pos] == '@') {
            return false;  // Reject userinfo to prevent credential/SSRF tricks.
        }
        pos++;
    }
    size_t auth_end = pos;
    if (auth_end == auth_start) {
        return false;
    }

    size_t host_start = auth_start;
    size_t host_end = auth_end;
    size_t port_start = auth_end;
    if (url.ptr[auth_start] == '[') {
        // Bracketed IPv6 literal: [::1]:8080
        size_t close_b = auth_start + 1u;
        while (close_b < auth_end && url.ptr[close_b] != ']') {
            close_b++;
        }
        if (close_b >= auth_end || close_b == auth_start + 1u) {
            return false;
        }
        host_start = auth_start + 1u;
        host_end = close_b;
        if (close_b + 1u < auth_end) {
            if (url.ptr[close_b + 1u] != ':') {
                return false;
            }
            port_start = close_b + 2u;
        }
    } else {
        // Look for optional :port.
        for (size_t i = auth_start; i < auth_end; i++) {
            if (url.ptr[i] == ':') {
                host_end = i;
                port_start = i + 1u;
                break;
            }
        }
    }

    size_t host_len = host_end - host_start;
    if (host_len == 0 || host_len >= sizeof(out->host)) {
        return false;
    }
    for (size_t i = 0; i < host_len; i++) {
        char c = url.ptr[host_start + i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '.' || c == ':';
        if (!ok) {
            return false;
        }
        out->host[i] = unfurl_ascii_lower(c);
    }
    out->host[host_len] = '\0';

    if (port_start < auth_end) {
        uint32_t port = 0;
        if (port_start >= auth_end) {
            return false;
        }
        for (size_t i = port_start; i < auth_end; i++) {
            char c = url.ptr[i];
            if (c < '0' || c > '9') {
                return false;
            }
            port = port * 10u + (uint32_t)(c - '0');
            if (port > 65535u) {
                return false;
            }
        }
        if (port == 0) {
            return false;
        }
        out->port = (uint16_t)port;
    }

    // Path + query (strip #fragment).
    size_t path_end = pos;
    while (path_end < url.len && url.ptr[path_end] != '#') {
        path_end++;
    }
    size_t path_len = path_end - pos;
    if (path_len == 0) {
        out->path[0] = '/';
        out->path[1] = '\0';
    } else if (url.ptr[pos] == '/') {
        if (path_len >= sizeof(out->path)) {
            return false;
        }
        memcpy(out->path, &url.ptr[pos], path_len);
        out->path[path_len] = '\0';
    } else {
        if (path_len + 1u >= sizeof(out->path)) {
            return false;
        }
        out->path[0] = '/';
        memcpy(&out->path[1], &url.ptr[pos], path_len);
        out->path[path_len + 1u] = '\0';
    }
    return true;
}

// ===========================================================================
// Strict SSRF IP validation
// ===========================================================================

bool unfurl_ipv4_is_public(uint32_t ip) {
    uint8_t a = (uint8_t)(ip >> 24);
    uint8_t b = (uint8_t)((ip >> 16) & 0xFFu);
    uint8_t c = (uint8_t)((ip >> 8) & 0xFFu);

    if (a == 0u) { return false; }                                // 0.0.0.0/8 ("this" network)
    if (a == 10u) { return false; }                               // 10.0.0.0/8 (RFC1918)
    if (a == 100u && (b & 0xC0u) == 64u) { return false; }        // 100.64.0.0/10 (CGNAT RFC6598)
    if (a == 127u) { return false; }                              // 127.0.0.0/8 (loopback)
    if (a == 169u && b == 254u) { return false; }                 // 169.254.0.0/16 (link-local / cloud metadata)
    if (a == 172u && b >= 16u && b <= 31u) { return false; }      // 172.16.0.0/12 (RFC1918)
    if (a == 192u && b == 0u && c == 0u) { return false; }        // 192.0.0.0/24 (IETF protocol)
    if (a == 192u && b == 0u && c == 2u) { return false; }        // 192.0.2.0/24 (TEST-NET-1)
    if (a == 192u && b == 168u) { return false; }                 // 192.168.0.0/16 (RFC1918)
    if (a == 198u && (b == 18u || b == 19u)) { return false; }    // 198.18.0.0/15 (benchmark)
    if (a == 198u && b == 51u && c == 100u) { return false; }     // 198.51.100.0/24 (TEST-NET-2)
    if (a == 203u && b == 0u && c == 113u) { return false; }      // 203.0.113.0/24 (TEST-NET-3)
    if (a >= 224u) { return false; }                              // 224.0.0.0/4 multicast + 240/4 reserved + broadcast
    return true;
}

bool unfurl_ipv6_is_public(const uint8_t addr[16]) {
    if (addr == NULL) {
        return false;
    }
    // Check all-zero (::) and loopback (::1).
    bool first15_zero = true;
    for (size_t i = 0; i < 15u; i++) {
        if (addr[i] != 0u) {
            first15_zero = false;
            break;
        }
    }
    if (first15_zero && (addr[15] == 0u || addr[15] == 1u)) {
        return false;
    }
    // IPv4-mapped IPv6 ::ffff:0:0/96
    bool is_v4_mapped = true;
    for (size_t i = 0; i < 10u; i++) {
        if (addr[i] != 0u) {
            is_v4_mapped = false;
            break;
        }
    }
    if (is_v4_mapped && addr[10] == 0xFFu && addr[11] == 0xFFu) {
        uint32_t v4 = ((uint32_t)addr[12] << 24) | ((uint32_t)addr[13] << 16) |
                      ((uint32_t)addr[14] << 8) | (uint32_t)addr[15];
        return unfurl_ipv4_is_public(v4);
    }
    // NAT64 well-known prefix 64:ff9b::/96 -> check embedded IPv4
    if (addr[0] == 0x00u && addr[1] == 0x64u && addr[2] == 0xFFu && addr[3] == 0x9Bu) {
        uint32_t v4 = ((uint32_t)addr[12] << 24) | ((uint32_t)addr[13] << 16) |
                      ((uint32_t)addr[14] << 8) | (uint32_t)addr[15];
        return unfurl_ipv4_is_public(v4);
    }
    // Unique local addresses fc00::/7
    if ((addr[0] & 0xFEu) == 0xFCu) {
        return false;
    }
    // Link-local fe80::/10 and deprecated site-local fec0::/10
    if (addr[0] == 0xFEu && (addr[1] & 0xC0u) == 0x80u) {
        return false;
    }
    if (addr[0] == 0xFEu && (addr[1] & 0xC0u) == 0xC0u) {
        return false;
    }
    // Multicast ff00::/8
    if (addr[0] == 0xFFu) {
        return false;
    }
    // Documentation 2001:db8::/32
    if (addr[0] == 0x20u && addr[1] == 0x01u && addr[2] == 0x0Du && addr[3] == 0xB8u) {
        return false;
    }
    // Only allow global unicast (2000::/3).
    return (addr[0] & 0xE0u) == 0x20u;
}

bool unfurl_sockaddr_is_public(const struct sockaddr *sa) {
    if (sa == NULL) {
        return false;
    }
    if (sa->sa_family == AF_INET) {
        struct sockaddr_in sin;
        memcpy(&sin, sa, sizeof(sin));
        return unfurl_ipv4_is_public(ntohl(sin.sin_addr.s_addr));
    }
    if (sa->sa_family == AF_INET6) {
        struct sockaddr_in6 sin6;
        memcpy(&sin6, sa, sizeof(sin6));
        return unfurl_ipv6_is_public(sin6.sin6_addr.s6_addr);
    }
    return false;
}

// ===========================================================================
// OpenGraph HTML parser
// ===========================================================================

static void unfurl_decode_copy(StrSlice src, char *out, size_t cap) {
    if (cap == 0) {
        return;
    }
    size_t w = 0;
    size_t i = 0;
    bool last_space = true;
    while (i < src.len && w + 1u < cap) {
        if (src.ptr[i] == '&') {
            char decoded = 0;
            size_t adv = 0;
            if (unfurl_ci_prefix(&src.ptr[i], src.len - i, "&amp;")) { decoded = '&'; adv = 5u; }
            else if (unfurl_ci_prefix(&src.ptr[i], src.len - i, "&lt;")) { decoded = '<'; adv = 4u; }
            else if (unfurl_ci_prefix(&src.ptr[i], src.len - i, "&gt;")) { decoded = '>'; adv = 4u; }
            else if (unfurl_ci_prefix(&src.ptr[i], src.len - i, "&quot;")) { decoded = '"'; adv = 6u; }
            else if (unfurl_ci_prefix(&src.ptr[i], src.len - i, "&#39;") ||
                     unfurl_ci_prefix(&src.ptr[i], src.len - i, "&apos;")) {
                decoded = '\'';
                adv = (src.ptr[i + 1u] == '#') ? 5u : 6u;
            }
            if (adv > 0) {
                out[w++] = decoded;
                last_space = false;
                i += adv;
                continue;
            }
        }
        uint32_t cp = 0;
        size_t step = utf8_decode(src.ptr, src.len, i, &cp);
        if (step == 0) {
            i++;
            continue;
        }
        if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n') {
            if (!last_space && w + 1u < cap) {
                out[w++] = ' ';
                last_space = true;
            }
        } else if (cp >= 0x20u && cp != 0x7Fu && !unicode_is_bidi_control(cp) && w + step < cap) {
            memcpy(&out[w], &src.ptr[i], step);
            w += step;
            last_space = false;
        }
        i += step;
    }
    while (w > 0 && out[w - 1u] == ' ') {
        w--;
    }
    out[w] = '\0';
}

static bool unfurl_read_attr(StrSlice tag, const char *attr_name, StrSlice *out_val) {
    size_t name_len = strlen(attr_name);
    size_t pos = 0;
    while (pos < tag.len) {
        while (pos < tag.len && (tag.ptr[pos] == ' ' || tag.ptr[pos] == '\t' ||
                                 tag.ptr[pos] == '\r' || tag.ptr[pos] == '\n')) {
            pos++;
        }
        size_t kstart = pos;
        while (pos < tag.len && tag.ptr[pos] != '=' && tag.ptr[pos] != ' ' &&
               tag.ptr[pos] != '\t' && tag.ptr[pos] != '\r' && tag.ptr[pos] != '\n' &&
               tag.ptr[pos] != '>') {
            pos++;
        }
        size_t kend = pos;
        while (pos < tag.len && (tag.ptr[pos] == ' ' || tag.ptr[pos] == '\t')) {
            pos++;
        }
        if (pos >= tag.len || tag.ptr[pos] != '=') {
            continue;
        }
        pos++;
        while (pos < tag.len && (tag.ptr[pos] == ' ' || tag.ptr[pos] == '\t')) {
            pos++;
        }
        size_t vstart = pos;
        size_t vend = pos;
        if (pos < tag.len && (tag.ptr[pos] == '"' || tag.ptr[pos] == '\'')) {
            char q = tag.ptr[pos++];
            vstart = pos;
            while (pos < tag.len && tag.ptr[pos] != q) {
                pos++;
            }
            vend = pos;
            if (pos < tag.len) {
                pos++;
            }
        } else {
            while (pos < tag.len && tag.ptr[pos] != ' ' && tag.ptr[pos] != '\t' &&
                   tag.ptr[pos] != '\r' && tag.ptr[pos] != '\n' && tag.ptr[pos] != '>') {
                pos++;
            }
            vend = pos;
        }
        if (kend - kstart == name_len && unfurl_ci_equals(str_make(&tag.ptr[kstart], kend - kstart), attr_name)) {
            *out_val = str_make(&tag.ptr[vstart], vend - vstart);
            return true;
        }
    }
    return false;
}

bool unfurl_parse_og_html(StrSlice html, UnfurlMetadata *out) {
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (html.ptr == NULL || html.len == 0) {
        return false;
    }
    // Scan only up to the first 128 KiB where <head> metadata lives.
    size_t limit = (html.len < 131072u) ? html.len : 131072u;
    char fallback_title[UNFURL_MAX_TITLE_BYTES] = {0};

    size_t pos = 0;
    while (pos < limit) {
        const char *lt = memchr(&html.ptr[pos], '<', limit - pos);
        if (lt == NULL) {
            break;
        }
        size_t tag_start = (size_t)(lt - html.ptr);
        const char *gt = memchr(&html.ptr[tag_start + 1u], '>', limit - (tag_start + 1u));
        if (gt == NULL) {
            break;
        }
        size_t tag_end = (size_t)(gt - html.ptr);
        StrSlice inner = str_make(&html.ptr[tag_start + 1u], tag_end - (tag_start + 1u));
        pos = tag_end + 1u;

        if (unfurl_ci_prefix(inner.ptr, inner.len, "/head")) {
            break;
        }
        if (unfurl_ci_prefix(inner.ptr, inner.len, "title") &&
            (inner.len == 5u || inner.ptr[5] == ' ' || inner.ptr[5] == '\t')) {
            if (fallback_title[0] == '\0') {
                size_t close_pos = pos;
                while (close_pos + 7u <= limit) {
                    if (unfurl_ci_prefix(&html.ptr[close_pos], limit - close_pos, "</title")) {
                        unfurl_decode_copy(str_make(&html.ptr[pos], close_pos - pos),
                                           fallback_title, sizeof(fallback_title));
                        break;
                    }
                    close_pos++;
                }
            }
            continue;
        }
        if (unfurl_ci_prefix(inner.ptr, inner.len, "meta") &&
            (inner.len > 4u && (inner.ptr[4] == ' ' || inner.ptr[4] == '\t' || inner.ptr[4] == '\n'))) {
            StrSlice attrs = str_make(inner.ptr + 4u, inner.len - 4u);
            StrSlice prop = {0};
            StrSlice content = {0};
            if (!unfurl_read_attr(attrs, "content", &content)) {
                continue;
            }
            if (!unfurl_read_attr(attrs, "property", &prop)) {
                if (!unfurl_read_attr(attrs, "name", &prop)) {
                    continue;
                }
            }
            if ((unfurl_ci_equals(prop, "og:title") || unfurl_ci_equals(prop, "twitter:title")) &&
                out->title[0] == '\0') {
                unfurl_decode_copy(content, out->title, sizeof(out->title));
            } else if ((unfurl_ci_equals(prop, "og:description") ||
                        unfurl_ci_equals(prop, "twitter:description") ||
                        unfurl_ci_equals(prop, "description")) &&
                       out->description[0] == '\0') {
                unfurl_decode_copy(content, out->description, sizeof(out->description));
            } else if (unfurl_ci_equals(prop, "og:site_name") && out->site_name[0] == '\0') {
                unfurl_decode_copy(content, out->site_name, sizeof(out->site_name));
            } else if ((unfurl_ci_equals(prop, "og:image") || unfurl_ci_equals(prop, "twitter:image")) &&
                       out->image_url[0] == '\0') {
                UnfurlParsedUrl img_parsed;
                if (unfurl_parse_url(content, &img_parsed) && content.len < sizeof(out->image_url)) {
                    memcpy(out->image_url, content.ptr, content.len);
                    out->image_url[content.len] = '\0';
                }
            }
        }
    }

    if (out->title[0] == '\0' && fallback_title[0] != '\0') {
        snprintf(out->title, sizeof(out->title), "%s", fallback_title);
    }
    out->has_metadata = (out->title[0] != '\0' || out->description[0] != '\0');
    return out->has_metadata;
}

// ===========================================================================
// Timed non-blocking socket / TLS fetch with strict SSRF checks
// ===========================================================================

static uint64_t unfurl_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static int unfurl_remaining_ms(uint64_t deadline_ms) {
    uint64_t now = unfurl_now_ms();
    if (now >= deadline_ms) {
        return 0;
    }
    uint64_t diff = deadline_ms - now;
    return (diff > 60000u) ? 60000 : (int)diff;
}

static int unfurl_connect_public(const UnfurlParsedUrl *parsed, uint64_t deadline_ms, ErrCode *out_err) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)parsed->port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;

    struct addrinfo *res = NULL;
    int gai = getaddrinfo(parsed->host, port_str, &hints, &res);
    if (gai != 0 || res == NULL) {
        *out_err = ERR_IO;
        return -1;
    }

    // Strict SSRF check: reject if ANY resolved address is non-public, OR pick
    // only a verified public address and connect directly to that sockaddr.
    int fd = -1;
    bool saw_private = false;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        if (!unfurl_sockaddr_is_public(ai->ai_addr)) {
            saw_private = true;
            continue;
        }
        int rem = unfurl_remaining_ms(deadline_ms);
        if (rem <= 0) {
            *out_err = ERR_TIMEOUT;
            break;
        }
        int s = plat_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0) {
            continue;
        }
        (void)plat_socket_set_nonblocking(s);
        int rc = plat_connect(s, ai->ai_addr, (socklen_t)ai->ai_addrlen);
        if (rc == 0) {
            fd = s;
            break;
        }
        if (errno == EINPROGRESS) {
            PlatPollFd pfd = plat_pollfd(s, POLLOUT);
            int prc = plat_poll(&pfd, 1, rem);
            if (prc > 0) {
                int so_err = 0;
                if (plat_getsockopt_int(s, SOL_SOCKET, SO_ERROR, &so_err) && so_err == 0) {
                    fd = s;
                    break;
                }
            }
        }
        plat_socket_close(s);
    }
    freeaddrinfo(res);
    if (fd < 0) {
        *out_err = saw_private ? ERR_INVALID_ARG : ERR_IO;
    } else {
        *out_err = ERR_OK;
    }
    return fd;
}

typedef struct {
    int fd;
#ifdef CLACK_HAVE_OPENSSL
    SSL_CTX *ssl_ctx;
    SSL *ssl;
#endif
} UnfurlConn;

static void unfurl_conn_close(UnfurlConn *c) {
#ifdef CLACK_HAVE_OPENSSL
    if (c->ssl != NULL) {
        SSL_shutdown(c->ssl);
        SSL_free(c->ssl);
        c->ssl = NULL;
    }
    if (c->ssl_ctx != NULL) {
        SSL_CTX_free(c->ssl_ctx);
        c->ssl_ctx = NULL;
    }
#endif
    plat_socket_close(c->fd);
    c->fd = -1;
}

static bool unfurl_wait_fd(int fd, short events, uint64_t deadline_ms) {
    int rem = unfurl_remaining_ms(deadline_ms);
    if (rem <= 0) {
        return false;
    }
    PlatPollFd pfd = plat_pollfd(fd, events);
    return plat_poll(&pfd, 1, rem) > 0;
}

static ErrCode unfurl_conn_write_all(UnfurlConn *c, const char *buf, size_t len, uint64_t deadline_ms) {
    size_t sent = 0;
    while (sent < len) {
#ifdef CLACK_HAVE_OPENSSL
        if (c->ssl != NULL) {
            int n = SSL_write(c->ssl, buf + sent, (int)(len - sent));
            if (n > 0) {
                sent += (size_t)n;
                continue;
            }
            int ssl_err = SSL_get_error(c->ssl, n);
            if (ssl_err == SSL_ERROR_WANT_READ) {
                if (!unfurl_wait_fd(c->fd, POLLIN, deadline_ms)) { return ERR_TIMEOUT; }
                continue;
            }
            if (ssl_err == SSL_ERROR_WANT_WRITE) {
                if (!unfurl_wait_fd(c->fd, POLLOUT, deadline_ms)) { return ERR_TIMEOUT; }
                continue;
            }
            return ERR_IO;
        }
#endif
        ssize_t n = plat_send(c->fd, buf + sent, len - sent);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if (!unfurl_wait_fd(c->fd, POLLOUT, deadline_ms)) {
                return ERR_TIMEOUT;
            }
            continue;
        }
        return ERR_IO;
    }
    return ERR_OK;
}

static ssize_t unfurl_conn_read(UnfurlConn *c, char *buf, size_t cap, uint64_t deadline_ms) {
    for (;;) {
#ifdef CLACK_HAVE_OPENSSL
        if (c->ssl != NULL) {
            int n = SSL_read(c->ssl, buf, (int)cap);
            if (n >= 0) {
                return (ssize_t)n;
            }
            int ssl_err = SSL_get_error(c->ssl, n);
            if (ssl_err == SSL_ERROR_WANT_READ) {
                if (!unfurl_wait_fd(c->fd, POLLIN, deadline_ms)) { return -1; }
                continue;
            }
            if (ssl_err == SSL_ERROR_WANT_WRITE) {
                if (!unfurl_wait_fd(c->fd, POLLOUT, deadline_ms)) { return -1; }
                continue;
            }
            return -1;
        }
#endif
        ssize_t n = plat_recv(c->fd, buf, cap);
        if (n >= 0) {
            return n;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            if (!unfurl_wait_fd(c->fd, POLLIN, deadline_ms)) {
                return -1;
            }
            continue;
        }
        return -1;
    }
}

static bool unfurl_find_header_value(StrSlice headers, const char *name, char *out, size_t cap) {
    size_t nlen = strlen(name);
    size_t pos = 0;
    while (pos < headers.len) {
        size_t eol = pos;
        while (eol < headers.len && headers.ptr[eol] != '\n') {
            eol++;
        }
        size_t line_len = eol - pos;
        if (line_len > 0 && headers.ptr[pos + line_len - 1u] == '\r') {
            line_len--;
        }
        if (line_len > nlen + 1u && unfurl_ci_prefix(&headers.ptr[pos], line_len, name) &&
            headers.ptr[pos + nlen] == ':') {
            size_t v = pos + nlen + 1u;
            while (v < pos + line_len && (headers.ptr[v] == ' ' || headers.ptr[v] == '\t')) {
                v++;
            }
            size_t vlen = (pos + line_len) - v;
            if (vlen >= cap) {
                vlen = cap - 1u;
            }
            memcpy(out, &headers.ptr[v], vlen);
            out[vlen] = '\0';
            return true;
        }
        pos = (eol < headers.len) ? (eol + 1u) : headers.len;
    }
    return false;
}

static ErrCode unfurl_fetch_once(const UnfurlParsedUrl *parsed, uint64_t deadline_ms,
                                 UnfurlMetadata *out_meta, char *out_redirect, size_t redirect_cap) {
    out_redirect[0] = '\0';
    if (parsed->is_https) {
#ifndef CLACK_HAVE_OPENSSL
        return ERR_UNAVAILABLE;
#endif
    }

    ErrCode err = ERR_OK;
    UnfurlConn conn = {.fd = unfurl_connect_public(parsed, deadline_ms, &err)};
    if (conn.fd < 0) {
        return err;
    }

#ifdef CLACK_HAVE_OPENSSL
    if (parsed->is_https) {
        conn.ssl_ctx = SSL_CTX_new(TLS_client_method());
        if (conn.ssl_ctx == NULL) {
            unfurl_conn_close(&conn);
            return ERR_IO;
        }
        tls_use_system_roots(conn.ssl_ctx);
        SSL_CTX_set_verify(conn.ssl_ctx, SSL_VERIFY_PEER, NULL);
        conn.ssl = SSL_new(conn.ssl_ctx);
        if (conn.ssl == NULL) {
            unfurl_conn_close(&conn);
            return ERR_IO;
        }
        (void)SSL_set_tlsext_host_name(conn.ssl, parsed->host);
        X509_VERIFY_PARAM *vparam = SSL_get0_param(conn.ssl);
        if (vparam != NULL) {
            (void)X509_VERIFY_PARAM_set1_host(vparam, parsed->host, 0);
        }
        SSL_set_fd(conn.ssl, conn.fd);
        for (;;) {
            int rc = SSL_connect(conn.ssl);
            if (rc == 1) {
                break;
            }
            int ssl_err = SSL_get_error(conn.ssl, rc);
            if (ssl_err == SSL_ERROR_WANT_READ && unfurl_wait_fd(conn.fd, POLLIN, deadline_ms)) {
                continue;
            }
            if (ssl_err == SSL_ERROR_WANT_WRITE && unfurl_wait_fd(conn.fd, POLLOUT, deadline_ms)) {
                continue;
            }
            unfurl_conn_close(&conn);
            return ERR_IO;
        }
    }
#endif

    // Privacy-preserving HTTP/1.1 GET: no cookies, no Referer, no auth.
    char req[2048];
    int req_len = snprintf(req, sizeof(req),
                           "GET %s HTTP/1.1\r\n"
                           "Host: %s\r\n"
                           "User-Agent: Clack/1.0\r\n"
                           "Accept: text/html,application/xhtml+xml;q=0.9\r\n"
                           "Accept-Encoding: identity\r\n"
                           "Connection: close\r\n\r\n",
                           parsed->path, parsed->host);
    if (req_len <= 0 || (size_t)req_len >= sizeof(req)) {
        unfurl_conn_close(&conn);
        return ERR_INVALID_ARG;
    }
    err = unfurl_conn_write_all(&conn, req, (size_t)req_len, deadline_ms);
    if (err != ERR_OK) {
        unfurl_conn_close(&conn);
        return err;
    }

    size_t max_buf = 131072u;  // We only need <head> for OpenGraph, while strictly capping total read <= 2 MiB.
    char *buf = malloc(max_buf + 1u);
    if (buf == NULL) {
        unfurl_conn_close(&conn);
        return ERR_OUT_OF_MEMORY;
    }

    size_t stored = 0;
    size_t total_read = 0;
    size_t header_end = 0;
    bool have_headers = false;
    while (total_read < UNFURL_MAX_BODY_BYTES) {
        char chunk[4096];
        ssize_t n = unfurl_conn_read(&conn, chunk, sizeof(chunk), deadline_ms);
        if (n <= 0) {
            break;
        }
        total_read += (size_t)n;
        if (stored < max_buf) {
            size_t take = ((size_t)n <= max_buf - stored) ? (size_t)n : (max_buf - stored);
            memcpy(&buf[stored], chunk, take);
            stored += take;
            buf[stored] = '\0';
        }
        if (!have_headers) {
            const char *sep = strstr(buf, "\r\n\r\n");
            if (sep != NULL) {
                header_end = (size_t)(sep - buf) + 4u;
                have_headers = true;
            } else if (stored >= UNFURL_MAX_HEADER_BYTES) {
                break;
            }
        }
        if (have_headers && stored >= max_buf) {
            break;
        }
    }
    unfurl_conn_close(&conn);

    if (!have_headers || header_end < 12u) {
        free(buf);
        return ERR_MALFORMED_PACKET;
    }

    // Parse HTTP status code (e.g. "HTTP/1.1 200 OK").
    int status_code = 0;
    const char *sp = memchr(buf, ' ', header_end);
    if (sp != NULL && (size_t)(sp - buf) + 4u < header_end &&
        sp[1] >= '0' && sp[1] <= '9' && sp[2] >= '0' && sp[2] <= '9' && sp[3] >= '0' && sp[3] <= '9') {
        status_code = (sp[1] - '0') * 100 + (sp[2] - '0') * 10 + (sp[3] - '0');
    }

    StrSlice headers = str_make(buf, header_end);
    if (status_code == 301 || status_code == 302 || status_code == 303 ||
        status_code == 307 || status_code == 308) {
        char loc[UNFURL_MAX_URL_BYTES];
        if (unfurl_find_header_value(headers, "Location", loc, sizeof(loc)) && loc[0] != '\0') {
            int written = 0;
            if (loc[0] == '/') {
                written = snprintf(out_redirect, redirect_cap, "%s://%s%s",
                                   parsed->is_https ? "https" : "http", parsed->host, loc);
            } else {
                written = snprintf(out_redirect, redirect_cap, "%s", loc);
            }
            free(buf);
            // Never follow a cut-short URL: it would point somewhere else.
            if (written < 0 || (size_t)written >= redirect_cap) {
                out_redirect[0] = '\0';
                return ERR_IO;
            }
            return ERR_OK;
        }
        free(buf);
        return ERR_IO;
    }

    if (status_code < 200 || status_code >= 300) {
        free(buf);
        return ERR_IO;
    }

    char ctype[128] = {0};
    if (unfurl_find_header_value(headers, "Content-Type", ctype, sizeof(ctype))) {
        bool is_html = false;
        size_t clen = strlen(ctype);
        for (size_t i = 0; i < clen; i++) {
            if (unfurl_ci_prefix(&ctype[i], clen - i, "text/html") ||
                unfurl_ci_prefix(&ctype[i], clen - i, "application/xhtml")) {
                is_html = true;
                break;
            }
        }
        if (!is_html) {
            free(buf);
            return ERR_INVALID_ARG;
        }
    }

    StrSlice body = str_make(&buf[header_end], stored - header_end);
    bool ok = unfurl_parse_og_html(body, out_meta);
    free(buf);
    return ok ? ERR_OK : ERR_NOT_FOUND;
}

ErrCode unfurl_fetch_sync(StrSlice url, UnfurlMetadata *out) {
    if (out == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    char current[UNFURL_MAX_URL_BYTES];
    if (url.len == 0 || url.len >= sizeof(current)) {
        return ERR_INVALID_ARG;
    }
    memcpy(current, url.ptr, url.len);
    current[url.len] = '\0';

    uint64_t deadline = unfurl_now_ms() + UNFURL_TIMEOUT_MS;
    for (uint32_t hop = 0; hop <= UNFURL_MAX_REDIRECTS; hop++) {
        UnfurlParsedUrl parsed;
        if (!unfurl_parse_url(str_from_cstr(current), &parsed)) {
            return ERR_INVALID_ARG;
        }
        char next_url[UNFURL_MAX_URL_BYTES] = {0};
        ErrCode err = unfurl_fetch_once(&parsed, deadline, out, next_url, sizeof(next_url));
        if (err != ERR_OK) {
            return err;
        }
        if (next_url[0] == '\0') {
            return ERR_OK;
        }
        snprintf(current, sizeof(current), "%s", next_url);
    }
    return ERR_IO;  // Too many redirects.
}

// ===========================================================================
// Background worker thread
// ===========================================================================

typedef struct {
    char url[UNFURL_MAX_URL_BYTES];
} UnfurlRequest;

struct UnfurlWorker {
    Queue *requests;
    Queue *results;
    UnfurlWakeFn wake_fn;
    void *wake_ctx;
    pthread_t thread;
    atomic_bool stopping;
    bool started;
};

static void *unfurl_thread_main(void *arg) {
    UnfurlWorker *w = arg;
    while (!atomic_load(&w->stopping)) {
        UnfurlRequest req;
        if (queue_pop_wait(w->requests, &req, 100u) != ERR_OK) {
            continue;
        }
        if (atomic_load(&w->stopping)) {
            break;
        }
        UnfurlResult res;
        memset(&res, 0, sizeof(res));
        snprintf(res.url, sizeof(res.url), "%s", req.url);
        res.status = unfurl_fetch_sync(str_from_cstr(req.url), &res.meta);
        if (queue_try_push(w->results, &res) == ERR_OK && w->wake_fn != NULL) {
            w->wake_fn(w->wake_ctx);
        }
    }
    return NULL;
}

ErrCode unfurl_worker_start(UnfurlWakeFn wake_fn, void *wake_ctx, UnfurlWorker **out_worker) {
    if (out_worker == NULL) {
        return ERR_INVALID_ARG;
    }
    UnfurlWorker *w = calloc(1, sizeof(*w));
    if (w == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    w->wake_fn = wake_fn;
    w->wake_ctx = wake_ctx;
    atomic_init(&w->stopping, false);
    if (queue_create(UNFURL_QUEUE_CAP, sizeof(UnfurlRequest), &w->requests) != ERR_OK ||
        queue_create(UNFURL_QUEUE_CAP, sizeof(UnfurlResult), &w->results) != ERR_OK) {
        queue_destroy(&w->requests);
        queue_destroy(&w->results);
        free(w);
        return ERR_OUT_OF_MEMORY;
    }
    if (pthread_create(&w->thread, NULL, unfurl_thread_main, w) != 0) {
        queue_destroy(&w->requests);
        queue_destroy(&w->results);
        free(w);
        return ERR_IO;
    }
    w->started = true;
    *out_worker = w;
    return ERR_OK;
}

void unfurl_worker_stop(UnfurlWorker **worker) {
    if (worker == NULL || *worker == NULL) {
        return;
    }
    UnfurlWorker *w = *worker;
    atomic_store(&w->stopping, true);
    if (w->started) {
        pthread_join(w->thread, NULL);
    }
    queue_destroy(&w->requests);
    queue_destroy(&w->results);
    free(w);
    *worker = NULL;
}

bool unfurl_worker_submit(UnfurlWorker *worker, StrSlice url) {
    if (worker == NULL || url.len == 0 || url.len >= UNFURL_MAX_URL_BYTES) {
        return false;
    }
    UnfurlParsedUrl parsed;
    if (!unfurl_parse_url(url, &parsed)) {
        return false;
    }
    UnfurlRequest req;
    memset(&req, 0, sizeof(req));
    memcpy(req.url, url.ptr, url.len);
    req.url[url.len] = '\0';
    return queue_try_push(worker->requests, &req) == ERR_OK;
}

bool unfurl_worker_poll(UnfurlWorker *worker, UnfurlResult *out) {
    if (worker == NULL || out == NULL) {
        return false;
    }
    return queue_try_pop(worker->results, out) == ERR_OK;
}
