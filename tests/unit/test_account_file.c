#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "test_util.h"
#include "ui/account_file.h"

static bool endpoint(const char *text, char host[NET_MAX_HOST_BYTES + 1], uint16_t *port) {
    return account_endpoint_parse(str_from_cstr(text), host, port);
}

static void test_endpoint_parse(void) {
    char host[NET_MAX_HOST_BYTES + 1] = {0};
    uint16_t port = 0;
    CHECK(endpoint("chat.example.org:7200", host, &port) && strcmp(host, "chat.example.org") == 0 && port == 7200);
    CHECK(endpoint("  127.0.0.1:1 ", host, &port) && strcmp(host, "127.0.0.1") == 0 && port == 1);
    CHECK(endpoint("h:65535", host, &port) && port == 65535);

    port = 42;
    CHECK(!endpoint("h:0", host, &port));
    CHECK(!endpoint("h:65536", host, &port));
    CHECK(!endpoint("h:+80", host, &port));
    CHECK(!endpoint("h:080000", host, &port));
    CHECK(!endpoint("h:", host, &port));
    CHECK(!endpoint(":80", host, &port));
    CHECK(!endpoint("host", host, &port));
    CHECK(!endpoint("a/b:80", host, &port));     // No path separators, ever.
    CHECK(!endpoint("a b:80", host, &port));
    // Part 13: IPv6 needs brackets; hostile shapes are refused.
    CHECK(!endpoint("::1:80", host, &port));
    CHECK(!endpoint("[::1]", host, &port));
    CHECK(!endpoint("[::1]80", host, &port));
    CHECK(!endpoint("[::1:80", host, &port));
    CHECK(!endpoint("[host]:80", host, &port));
    CHECK(!endpoint("[::1%en0]:80", host, &port));   // No zone ids.
    CHECK(!endpoint("[::g]:80", host, &port));
    CHECK(!endpoint("[1:2:3:4:5:6:7:8:9]:80", host, &port));
    CHECK(!endpoint("[::1/../x]:80", host, &port));
    CHECK(port == 42);  // Failures leave the output alone.

    CHECK(endpoint("[::1]:7200", host, &port) && strcmp(host, "::1") == 0 && port == 7200);
    CHECK(endpoint("[2001:db8::42]:443", host, &port) && strcmp(host, "2001:db8::42") == 0 && port == 443);
    char text[ACCOUNT_ENDPOINT_MAX_BYTES];
    CHECK(account_endpoint_format("::1", 7200, text, sizeof(text)) == ERR_OK && strcmp(text, "[::1]:7200") == 0);
    CHECK(account_endpoint_format("h", 9, text, sizeof(text)) == ERR_OK && strcmp(text, "h:9") == 0);
    CHECK(account_endpoint_format("a/b", 9, text, sizeof(text)) != ERR_OK);
}

static void test_ipv6_db_path(void) {
    AccountRef ref = {0};
    CHECK(account_file_parse(str_from_cstr("alice\n[::1]:7200\n"), &ref) && strcmp(ref.host, "::1") == 0);
    char path[256];
    CHECK(account_db_path("/d/", &ref, path, sizeof(path)) == ERR_OK);
    CHECK(strcmp(path, "/d/clack-alice@__1-7200.db") == 0);  // No ':' in file names.
    char contents[128];
    size_t len = 0;
    CHECK(account_file_format(&ref, contents, sizeof(contents), &len) == ERR_OK);
    CHECK(strcmp(contents, "alice\n[::1]:7200\n") == 0);
}

static void test_file_parse_and_format(void) {
    AccountRef ref = {0};
    CHECK(account_file_parse(str_from_cstr("alice\nchat.example.org:7200\n"), &ref));
    CHECK(strcmp(ref.user_name, "alice") == 0 && strcmp(ref.host, "chat.example.org") == 0 && ref.port == 7200);
    CHECK(account_file_parse(str_from_cstr("bob\r\nh:9\r\n"), &ref) && strcmp(ref.user_name, "bob") == 0);
    CHECK(account_file_parse(str_from_cstr("carol\nh:9"), &ref) && ref.port == 9);  // Final newline optional.

    CHECK(!account_file_parse(str_from_cstr("alice\nh:9\nextra\n"), &ref));
    CHECK(!account_file_parse(str_from_cstr("alice\nh:9\n\n"), &ref));
    CHECK(!account_file_parse(str_from_cstr("alice\n"), &ref));
    CHECK(!account_file_parse(str_from_cstr("../x\nh:9\n"), &ref));
    CHECK(!account_file_parse(str_from_cstr("\nh:9\n"), &ref));
    CHECK(!account_file_parse(str_make("al\0ce\nh:9\n", 11), &ref));
    CHECK(strcmp(ref.user_name, "carol") == 0);  // Untouched by failures.

    char out[ACCOUNT_FILE_MAX_BYTES];
    size_t len = 0;
    CHECK(account_file_format(&ref, out, sizeof(out), &len) == ERR_OK);
    CHECK(len == strlen("carol\nh:9\n") && memcmp(out, "carol\nh:9\n", len) == 0);
    CHECK(account_file_format(&ref, out, 4, &len) == ERR_BUFFER_TOO_SMALL);
    AccountRef bad = ref;
    bad.port = 0;
    CHECK(account_file_format(&bad, out, sizeof(out), &len) == ERR_INVALID_ARG);
}

static void test_db_path(void) {
    AccountRef ref = {0};
    CHECK(account_file_parse(str_from_cstr("dora\n127.0.0.1:7311\n"), &ref));
    char path[256];
    CHECK(account_db_path("/data/", &ref, path, sizeof(path)) == ERR_OK);
    CHECK(strcmp(path, "/data/clack-dora@127.0.0.1-7311.db") == 0);
    CHECK(account_db_path("/data/", &ref, path, 10) == ERR_BUFFER_TOO_SMALL && path[0] == '\0');
    memcpy(ref.user_name, "a/b", 4);
    CHECK(account_db_path("/data/", &ref, path, sizeof(path)) == ERR_INVALID_ARG);
}

// Save then load through a real file, and refuse a planted oversized one.
static void test_file_save_and_load(void) {
    const char *tmp = getenv("TMPDIR");
    char dir[512];
    int n = snprintf(dir, sizeof(dir), "%s/clack-account-test-XXXXXX", (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp");
    CHECK(n > 0 && (size_t)n < sizeof(dir));
    if (mkdtemp(dir) == NULL) {
        CHECK(false);
        return;
    }
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", dir, ACCOUNT_FILE_NAME);

    AccountRef loaded = {0};
    CHECK(account_file_load(path, &loaded) == ERR_NOT_FOUND);
    AccountRef ref = {0};
    CHECK(account_file_parse(str_from_cstr("eve\nchat.example.org:7200\n"), &ref));
    CHECK(account_file_save(path, &ref) == ERR_OK);
    CHECK(account_file_load(path, &loaded) == ERR_OK);
    CHECK(strcmp(loaded.user_name, "eve") == 0 && strcmp(loaded.host, "chat.example.org") == 0);
    CHECK(loaded.port == 7200);

    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    for (size_t i = 0; f != NULL && i < ACCOUNT_FILE_MAX_BYTES + 1; i++) {
        fputc('a', f);
    }
    if (f != NULL) {
        fclose(f);
    }
    CHECK(account_file_load(path, &loaded) == ERR_INVALID_ARG);
    remove(path);
    rmdir(dir);
}

int main(void) {
    RUN_TEST(test_endpoint_parse);
    RUN_TEST(test_ipv6_db_path);
    RUN_TEST(test_file_parse_and_format);
    RUN_TEST(test_db_path);
    RUN_TEST(test_file_save_and_load);
    return test_finish("account_file");
}
