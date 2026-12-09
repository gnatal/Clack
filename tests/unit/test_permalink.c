// Part 14A: clack:// permalink parser. Every URI here is hostile input; the
// parser must accept exactly clack://<32 hex>/<id>/<id> and nothing else.

#include <stdint.h>
#include <string.h>

#include "test_util.h"
#include "ui/permalink.h"

#define FP_HEX     "0123456789abcdef0123456789abcdef"
#define FP_DISPLAY "0123 4567 89ab cdef 0123 4567 89ab cdef"

static bool parses(const char *uri, Permalink *out) {
    return permalink_parse(str_from_cstr(uri), out) == ERR_OK;
}

static void test_parse_valid(void) {
    Permalink link = {0};
    CHECK(parses("clack://" FP_HEX "/12/345", &link));
    CHECK(strcmp(link.hub_fp_hex, FP_HEX) == 0);
    CHECK(link.channel_id == 12 && link.message_id == 345);

    // Scheme is case-insensitive; uppercase hex is lowercased.
    CHECK(parses("CLACK://0123456789ABCDEF0123456789ABCDEF/1/1", &link));
    CHECK(strcmp(link.hub_fp_hex, FP_HEX) == 0);

    // INT64_MAX ids are the largest accepted.
    CHECK(parses("clack://" FP_HEX "/9223372036854775807/9223372036854775807", &link));
    CHECK(link.channel_id == (uint64_t)INT64_MAX && link.message_id == (uint64_t)INT64_MAX);
}

static void test_parse_rejects_junk(void) {
    static const char *const bad[] = {
        "",
        "clack://",
        "clack:/" FP_HEX "/1/2",
        "http://" FP_HEX "/1/2",
        "clackx://" FP_HEX "/1/2",
        "clack://" FP_HEX "/1/2/",            // Trailing slash.
        "clack://" FP_HEX "/1/2/3",           // Extra segment.
        "clack://" FP_HEX "/1/2?x=1",         // Query.
        "clack://" FP_HEX "/1/2#frag",        // Fragment.
        "clack://" FP_HEX "/1",               // Missing message.
        "clack://" FP_HEX "//2",              // Empty id.
        "clack://" FP_HEX "/0/2",             // Zero id.
        "clack://" FP_HEX "/1/0",
        "clack://" FP_HEX "/01/2",            // Leading zero.
        "clack://" FP_HEX "/+1/2",            // Sign.
        "clack://" FP_HEX "/-1/2",
        "clack://" FP_HEX "/1/9223372036854775808",   // INT64_MAX + 1.
        "clack://" FP_HEX "/1/99999999999999999999",  // 20 digits.
        "clack://" FP_HEX "/1/2 ",            // Whitespace.
        " clack://" FP_HEX "/1/2",
        "clack://" FP_HEX "/1%32/2",          // Percent-encoding.
        "clack://0123456789abcdef0123456789abcde/1/2",    // 31 hex digits.
        "clack://0123456789abcdef0123456789abcdef0/1/2",  // 33 hex digits.
        "clack://0123456789abcdef0123456789abcdeg/1/2",   // Non-hex.
        "clack://0123 4567 89ab cdef 0123 4567 89ab cdef/1/2",  // Display form.
        "clack://user@" FP_HEX "/1/2",
        "clack://" FP_HEX ":443/1/2",
        "clack://invite/abcdef",
        "clack://" FP_HEX "/1/2\n",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        Permalink link = {0};
        bool ok = parses(bad[i], &link);
        if (ok) {
            fprintf(stderr, "  accepted: \"%s\"\n", bad[i]);
        }
        CHECK(!ok);
    }
}

static void test_parse_rejects_embedded_nul_and_oversize(void) {
    Permalink link = {0};
    // An embedded NUL must not truncate validation.
    static const char with_nul[] = "clack://" FP_HEX "/1/2\0junk";
    CHECK(permalink_parse(str_make(with_nul, sizeof(with_nul) - 1u), &link) != ERR_OK);

    char big[256];
    memset(big, '1', sizeof(big));
    memcpy(big, "clack://" FP_HEX "/1/", 43);
    CHECK(permalink_parse(str_make(big, sizeof(big)), &link) != ERR_OK);

    CHECK(permalink_parse(str_from_cstr("clack://" FP_HEX "/1/2"), NULL) == ERR_INVALID_ARG);
}

static void test_failure_leaves_output_untouched(void) {
    Permalink link = {0};
    link.channel_id = 77;
    CHECK(!parses("clack://" FP_HEX "/1/2?evil", &link));
    CHECK(link.channel_id == 77);
}

static void test_format_and_match(void) {
    char buf[PERMALINK_MAX_URI_BYTES + 1];
    size_t len = 0;
    CHECK(permalink_format(str_from_cstr(FP_DISPLAY), 12, 345, buf, sizeof(buf), &len) == ERR_OK);
    CHECK(strcmp(buf, "clack://" FP_HEX "/12/345") == 0 && len == strlen(buf));

    Permalink link = {0};
    CHECK(parses(buf, &link));
    CHECK(permalink_matches_hub(&link, str_from_cstr(FP_DISPLAY)));
    CHECK(permalink_matches_hub(&link, str_from_cstr(FP_HEX)));
    CHECK(!permalink_matches_hub(&link, str_from_cstr("ffff 4567 89ab cdef 0123 4567 89ab cdef")));
    CHECK(!permalink_matches_hub(&link, str_from_cstr("")));

    // Worst-case URI fits the advertised maximum exactly.
    CHECK(permalink_format(str_from_cstr(FP_HEX), (uint64_t)INT64_MAX, (uint64_t)INT64_MAX, buf, sizeof(buf),
                           &len) == ERR_OK);
    CHECK(len == PERMALINK_MAX_URI_BYTES);
    CHECK(permalink_format(str_from_cstr(FP_HEX), 1, 2, buf, 10, &len) == ERR_BUFFER_TOO_SMALL);
    CHECK(permalink_format(str_from_cstr(FP_HEX), 0, 2, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
    CHECK(permalink_format(str_from_cstr(FP_HEX), 1, (uint64_t)INT64_MAX + 1u, buf, sizeof(buf), &len) ==
          ERR_INVALID_ARG);
    CHECK(permalink_format(str_from_cstr("abc"), 1, 2, buf, sizeof(buf), &len) == ERR_INVALID_ARG);
}

static void test_normalize_and_scheme(void) {
    char hex[PERMALINK_FP_HEX_CHARS + 1];
    CHECK(permalink_normalize_fingerprint(str_from_cstr(FP_DISPLAY), hex));
    CHECK(strcmp(hex, FP_HEX) == 0);
    CHECK(!permalink_normalize_fingerprint(str_from_cstr("0123 4567"), hex));
    CHECK(!permalink_normalize_fingerprint(str_from_cstr(FP_DISPLAY " 00"), hex));
    CHECK(!permalink_normalize_fingerprint(str_from_cstr("zz23 4567 89ab cdef 0123 4567 89ab cdef"), hex));

    CHECK(permalink_has_scheme(str_from_cstr("Clack://anything")));
    CHECK(!permalink_has_scheme(str_from_cstr("/Users/me/file.png")));
    CHECK(!permalink_has_scheme(str_from_cstr("clack:")));
}

int main(void) {
    RUN_TEST(test_parse_valid);
    RUN_TEST(test_parse_rejects_junk);
    RUN_TEST(test_parse_rejects_embedded_nul_and_oversize);
    RUN_TEST(test_failure_leaves_output_untouched);
    RUN_TEST(test_format_and_match);
    RUN_TEST(test_normalize_and_scheme);
    return test_finish("permalink");
}
