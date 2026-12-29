#include <string.h>

#include "platform/plat_proc.h"
#include "platform/plat_toast.h"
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

#define TOAST_HEAD "<toast><visual><binding template=\"ToastGeneric\"><text>"
#define TOAST_TAIL "</text></binding></visual><audio silent=\"true\"/></toast>"

static void test_toast_xml(void) {
    char out[PLAT_TOAST_XML_BYTES];
    CHECK(plat_toast_xml("#general: Ana", "caf\xC3\xA9 \"ok\"", out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, TOAST_HEAD "#general: Ana</text><text>caf\xC3\xA9 \"ok\"" TOAST_TAIL) == 0);
    CHECK(plat_toast_xml("a&b", "</text><image src=\"http://x/\"/>", out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, TOAST_HEAD "a&amp;b</text><text>&lt;/text&gt;&lt;image src=\"http://x/\"/&gt;" TOAST_TAIL) == 0);
    CHECK(plat_toast_xml("a\x01" "b\n", "c\xEF\xBF\xBE" "d\xEF\xBF\xBF" "e\xEF\xBF\xBD", out, sizeof(out)) == ERR_OK);
    CHECK(strcmp(out, TOAST_HEAD "ab</text><text>cde\xEF\xBF\xBD" TOAST_TAIL) == 0);
    CHECK(plat_toast_xml("ok", "bad\xFF", out, sizeof(out)) == ERR_INVALID_UTF8 && out[0] == '\0');
    CHECK(plat_toast_xml(NULL, "b", out, sizeof(out)) == ERR_INVALID_ARG);
    CHECK(plat_toast_xml("a", "b", out, 0) == ERR_INVALID_ARG);
}

static void test_toast_xml_bounds(void) {
    char title[NOTIFY_BANNER_TITLE_BYTES];
    char body[NOTIFY_BANNER_BODY_BYTES];
    memset(title, '&', sizeof(title));
    memset(body, '&', sizeof(body));
    title[sizeof(title) - 1u] = '\0';
    body[sizeof(body) - 1u] = '\0';
    char out[PLAT_TOAST_XML_BYTES];
    CHECK(plat_toast_xml(title, body, out, sizeof(out)) == ERR_OK);
    size_t need = strlen(out) + 1u;
    CHECK(plat_toast_xml(title, body, out, need) == ERR_OK);
    CHECK(plat_toast_xml(title, body, out, need - 1u) == ERR_BUFFER_TOO_SMALL && out[0] == '\0');
    CHECK(plat_toast_xml(title, body, out, 1u) == ERR_BUFFER_TOO_SMALL && out[0] == '\0');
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
    RUN_TEST(test_toast_xml);
    RUN_TEST(test_toast_xml_bounds);
    RUN_TEST(test_helper_gets_argv_verbatim);
    return test_finish("os_notify");
}
