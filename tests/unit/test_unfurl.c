// Unit tests for Part 12 client-side link unfurling: URL validation, strict
// SSRF IPv4/IPv6 blocking, OpenGraph HTML parsing, and entity sanitization.

#include "platform/plat_net.h"
#include <netinet/in.h>
#include <string.h>

#include "net/unfurl.h"
#include "test_util.h"

static uint32_t v4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)c << 8) | (uint32_t)d;
}

static void test_url_parsing(void) {
    UnfurlParsedUrl u;
    CHECK(unfurl_parse_url(str_from_cstr("https://Example.COM/docs?a=1#frag"), &u));
    CHECK(u.is_https && u.port == 443u);
    CHECK(strcmp(u.host, "example.com") == 0);
    CHECK(strcmp(u.path, "/docs?a=1") == 0);

    CHECK(unfurl_parse_url(str_from_cstr("http://example.com:8080"), &u));
    CHECK(!u.is_https && u.port == 8080u && strcmp(u.path, "/") == 0);

    CHECK(unfurl_parse_url(str_from_cstr("http://[2606:2800:220:1::1]:8000/test"), &u));
    CHECK(strcmp(u.host, "2606:2800:220:1::1") == 0 && u.port == 8000u);

    // Rejected URLs: unsafe schemes, userinfo, control chars, bad ports.
    CHECK(!unfurl_parse_url(str_from_cstr("file:///etc/passwd"), &u));
    CHECK(!unfurl_parse_url(str_from_cstr("javascript:alert(1)"), &u));
    CHECK(!unfurl_parse_url(str_from_cstr("http://user:pass@example.com/"), &u));
    CHECK(!unfurl_parse_url(str_from_cstr("https://example.com:0/"), &u));
    CHECK(!unfurl_parse_url(str_from_cstr("https://example.com:70000/"), &u));
    CHECK(!unfurl_parse_url(str_from_cstr("https://example.com/a\r\nb"), &u));
}

static void test_ssrf_ipv4_and_ipv6(void) {
    // Public IPv4 allowed.
    CHECK(unfurl_ipv4_is_public(v4(93, 184, 216, 34)));
    CHECK(unfurl_ipv4_is_public(v4(1, 1, 1, 1)));
    CHECK(unfurl_ipv4_is_public(v4(8, 8, 8, 8)));

    // Loopback, RFC1918, link-local / cloud metadata, CGNAT, multicast, reserved blocked.
    CHECK(!unfurl_ipv4_is_public(v4(127, 0, 0, 1)));
    CHECK(!unfurl_ipv4_is_public(v4(127, 255, 255, 254)));
    CHECK(!unfurl_ipv4_is_public(v4(10, 0, 0, 1)));
    CHECK(!unfurl_ipv4_is_public(v4(172, 16, 0, 1)));
    CHECK(!unfurl_ipv4_is_public(v4(172, 31, 255, 255)));
    CHECK(unfurl_ipv4_is_public(v4(172, 32, 0, 1)));
    CHECK(!unfurl_ipv4_is_public(v4(192, 168, 1, 1)));
    CHECK(!unfurl_ipv4_is_public(v4(169, 254, 169, 254)));
    CHECK(!unfurl_ipv4_is_public(v4(100, 64, 0, 1)));
    CHECK(!unfurl_ipv4_is_public(v4(0, 0, 0, 0)));
    CHECK(!unfurl_ipv4_is_public(v4(224, 0, 0, 1)));
    CHECK(!unfurl_ipv4_is_public(v4(255, 255, 255, 255)));

    // IPv6 checks via inet_pton.
    uint8_t ip6[16];
    CHECK(inet_pton(AF_INET6, "2606:2800:220:1:248:1893:25c8:1946", ip6) == 1);
    CHECK(unfurl_ipv6_is_public(ip6));

    const char *blocked_v6[] = {
        "::1", "::", "fe80::1", "fc00::1", "fd12:3456::1", "ff02::1",
        "2001:db8::1", "::ffff:127.0.0.1", "::ffff:10.0.0.1", "::ffff:192.168.1.5",
        "::ffff:169.254.169.254", "64:ff9b::10.0.0.1",
    };
    for (size_t i = 0; i < sizeof(blocked_v6) / sizeof(blocked_v6[0]); i++) {
        CHECK(inet_pton(AF_INET6, blocked_v6[i], ip6) == 1);
        CHECK(!unfurl_ipv6_is_public(ip6));
    }
    // IPv4-mapped public address is allowed.
    CHECK(inet_pton(AF_INET6, "::ffff:93.184.216.34", ip6) == 1);
    CHECK(unfurl_ipv6_is_public(ip6));

    // sockaddr wrapper check.
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    CHECK(inet_pton(AF_INET, "127.0.0.1", &sin.sin_addr) == 1);
    CHECK(!unfurl_sockaddr_is_public((const struct sockaddr *)&sin));
    CHECK(inet_pton(AF_INET, "93.184.216.34", &sin.sin_addr) == 1);
    CHECK(unfurl_sockaddr_is_public((const struct sockaddr *)&sin));

    // Live fetch against loopback must fail immediately due to SSRF check.
    UnfurlMetadata meta;
    CHECK(unfurl_fetch_sync(str_from_cstr("http://127.0.0.1:80/"), &meta) == ERR_INVALID_ARG);
}

static void test_opengraph_html_parser(void) {
    const char *html =
        "<!doctype html><html><head>"
        "<title>Fallback &amp; Title</title>"
        "<meta property=\"og:site_name\" content=\"Clack Docs\">"
        "<meta property=\"og:title\" content=\"Protocol &lt;v11&gt; &amp; &quot;Threads&quot;\">"
        "<meta property=\"og:description\" content=\"E2EE   threads &amp; &#39;markdown&#39;\xE2\x80\xAE!\">"
        "<meta property=\"og:image\" content=\"https://clack.dev/preview.png\">"
        "</head><body>ignored</body></html>";

    UnfurlMetadata meta;
    CHECK(unfurl_parse_og_html(str_from_cstr(html), &meta));
    CHECK(meta.has_metadata);
    CHECK(strcmp(meta.site_name, "Clack Docs") == 0);
    CHECK(strcmp(meta.title, "Protocol <v11> & \"Threads\"") == 0);
    CHECK(strcmp(meta.description, "E2EE threads & 'markdown'!") == 0);  // Bidi stripped & spaces collapsed.
    CHECK(strcmp(meta.image_url, "https://clack.dev/preview.png") == 0);

    // Fallback to <title> and reject unsafe og:image scheme.
    const char *fallback_html =
        "<html><head><title>Plain Page</title>"
        "<meta property=\"og:image\" content=\"javascript:evil()\"></head></html>";
    CHECK(unfurl_parse_og_html(str_from_cstr(fallback_html), &meta));
    CHECK(strcmp(meta.title, "Plain Page") == 0);
    CHECK(meta.image_url[0] == '\0');
}

int main(void) {
    RUN_TEST(test_url_parsing);
    RUN_TEST(test_ssrf_ipv4_and_ipv6);
    RUN_TEST(test_opengraph_html_parser);
    return test_finish("unfurl");
}
