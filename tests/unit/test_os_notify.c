#include <string.h>

#include "platform/plat_proc.h"
#include "test_util.h"
#include "ui/model/personal/notify_rules.h"

static const char *clean(const char *in, char *out, size_t cap) {
    notify_clean_banner_text(str_from_cstr(in), out, cap);
    return out;
}

static void test_banner_text(void) {
    char out[NOTIFY_BANNER_BODY_BYTES];
    CHECK(strcmp(clean("hello", out, sizeof(out)), "hello") == 0);
    CHECK(strcmp(clean("a\nb\tc", out, sizeof(out)), "a b c") == 0);
    CHECK(strcmp(clean("bell\a esc\x1b[31m del\x7f", out, sizeof(out)), "bell esc[31m del") == 0);
    CHECK(strcmp(clean("--help", out, sizeof(out)), "\xE2\x80\x90-help") == 0);
    CHECK(strcmp(clean("a\xC2\x85" "b\xE2\x80\xAE" "c\xE2\x81\xA6" "d", out, sizeof(out)), "abcd") == 0);
    CHECK(strcmp(clean("caf\xC3\xA9 \xF0\x9F\x8E\x89", out, sizeof(out)), "caf\xC3\xA9 \xF0\x9F\x8E\x89") == 0);
    CHECK(strcmp(clean("ok\xFF", out, sizeof(out)), "") == 0);
    char small[6];
    CHECK(strcmp(clean("ab\xC3\xA9\xC3\xA9", small, sizeof(small)), "ab\xC3\xA9") == 0);
    char tiny[1] = {'x'};
    CHECK(strcmp(clean("abc", tiny, sizeof(tiny)), "") == 0);
    notify_clean_banner_text(str_from_cstr("abc"), NULL, 0);
}

static void test_helper_gets_argv_verbatim(void) {
#if defined(_WIN32)
    PlatChild child = {0};
    const char *argv[] = {"cmd", NULL};
    CHECK(plat_spawn(argv, &child) == ERR_UNAVAILABLE && child.pid == 0);
    fprintf(stderr, "  (Windows: no helper processes)\n");
#else
    const char *same[] = {"test", "$(echo x); rm -rf /nonexistent", "=", "$(echo x); rm -rf /nonexistent", NULL};
    PlatChild child = {0};
    CHECK(plat_spawn(same, &child) == ERR_OK && child.pid > 0);
    CHECK(plat_child_wait(&child) == 0);
    const char *expanded[] = {"test", "$(echo x)", "=", "x", NULL};
    CHECK(plat_spawn(expanded, &child) == ERR_OK);
    CHECK(plat_child_wait(&child) == 1);
    const char *missing[] = {"clack-no-such-helper-binary", NULL};
    ErrCode err = plat_spawn(missing, &child);
    CHECK(err == ERR_UNAVAILABLE || plat_child_wait(&child) == 127);
    CHECK(plat_spawn(NULL, &child) == ERR_INVALID_ARG);
#endif
}

int main(void) {
    RUN_TEST(test_banner_text);
    RUN_TEST(test_helper_gets_argv_verbatim);
    return test_finish("os_notify");
}
