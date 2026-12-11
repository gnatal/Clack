// Part 17: what reaches an OS notification is safe.
//   * Banner text (hostile message content) is cleaned: valid UTF-8 only,
//     no control or bidi-override characters, bounded, never an option.
//   * Helpers are started with an argv array and no shell: shell syntax in
//     an argument arrives verbatim (POSIX; Windows uses Win32 APIs instead).

#include <string.h>

#include "platform/plat_proc.h"
#include "test_util.h"
#include "ui/notify_rules.h"

static const char *clean(const char *in, char *out, size_t cap) {
    notify_clean_banner_text(str_from_cstr(in), out, cap);
    return out;
}

static void test_banner_text(void) {
    char out[NOTIFY_BANNER_BODY_BYTES];
    CHECK(strcmp(clean("hello", out, sizeof(out)), "hello") == 0);
    CHECK(strcmp(clean("a\nb\tc", out, sizeof(out)), "a b c") == 0);
    CHECK(strcmp(clean("bell\a esc\x1b[31m del\x7f", out, sizeof(out)), "bell esc[31m del") == 0);
    // A leading '-' must not read as a helper option.
    CHECK(strcmp(clean("--help", out, sizeof(out)), "\xE2\x80\x90-help") == 0);
    // C1 controls and bidi overrides / isolates are dropped; other
    // non-ASCII text is kept.
    CHECK(strcmp(clean("a\xC2\x85" "b\xE2\x80\xAE" "c\xE2\x81\xA6" "d", out, sizeof(out)), "abcd") == 0);
    CHECK(strcmp(clean("caf\xC3\xA9 \xF0\x9F\x8E\x89", out, sizeof(out)), "caf\xC3\xA9 \xF0\x9F\x8E\x89") == 0);
    // Invalid UTF-8 gives nothing at all.
    CHECK(strcmp(clean("ok\xFF", out, sizeof(out)), "") == 0);
    // Bounded, and never split inside a character.
    char small[6];
    CHECK(strcmp(clean("ab\xC3\xA9\xC3\xA9", small, sizeof(small)), "ab\xC3\xA9") == 0);
    char tiny[1] = {'x'};
    CHECK(strcmp(clean("abc", tiny, sizeof(tiny)), "") == 0);
    notify_clean_banner_text(str_from_cstr("abc"), NULL, 0);  // No crash.
}

static void test_helper_gets_argv_verbatim(void) {
#if defined(_WIN32)
    PlatChild child = {0};
    const char *argv[] = {"cmd", NULL};
    CHECK(plat_spawn(argv, &child) == ERR_UNAVAILABLE && child.pid == 0);
    fprintf(stderr, "  (Windows: no helper processes)\n");
#else
    // `test A = B` exits 0 only if A and B arrive as the same literal
    // string. Through a shell, $(...) and ; would have been interpreted.
    const char *same[] = {"test", "$(echo x); rm -rf /nonexistent", "=", "$(echo x); rm -rf /nonexistent", NULL};
    PlatChild child = {0};
    CHECK(plat_spawn(same, &child) == ERR_OK && child.pid > 0);
    CHECK(plat_child_wait(&child) == 0);
    const char *expanded[] = {"test", "$(echo x)", "=", "x", NULL};
    CHECK(plat_spawn(expanded, &child) == ERR_OK);
    CHECK(plat_child_wait(&child) == 1);  // Not equal: nothing was expanded.
    const char *missing[] = {"clack-no-such-helper-binary", NULL};
    ErrCode err = plat_spawn(missing, &child);
    // posix_spawnp reports a missing program either at once or as exit 127.
    CHECK(err == ERR_UNAVAILABLE || plat_child_wait(&child) == 127);
    CHECK(plat_spawn(NULL, &child) == ERR_INVALID_ARG);
#endif
}

int main(void) {
    RUN_TEST(test_banner_text);
    RUN_TEST(test_helper_gets_argv_verbatim);
    return test_finish("os_notify");
}
