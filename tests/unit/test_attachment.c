// Attachment metadata (Part 3): display names can never become paths.

#include <string.h>

#include "core/attachment.h"
#include "test_util.h"

static bool name_ok(const char *name) {
    return attachment_name_is_valid(str_from_cstr(name));
}

static void test_name_validation(void) {
    CHECK(name_ok("photo.png"));
    CHECK(name_ok("résumé final (2).pdf"));
    CHECK(!name_ok(""));
    CHECK(!name_ok("."));
    CHECK(!name_ok(".."));
    CHECK(!name_ok("../../etc/passwd"));
    CHECK(!name_ok("dir/file"));
    CHECK(!name_ok("dir\\file"));
    CHECK(!name_ok("bell\a.txt"));
    CHECK(!name_ok("\xC0\xAF"));  // Overlong '/' in UTF-8.
    char long_name[ATTACH_MAX_NAME_BYTES + 2];
    memset(long_name, 'a', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    CHECK(!name_ok(long_name));
    long_name[ATTACH_MAX_NAME_BYTES] = '\0';
    CHECK(name_ok(long_name));
}

static void test_name_from_path_is_sanitised(void) {
    Attachment att = {0};
    attachment_set_name_from_path(&att, str_from_cstr("/Users/me/Pictures/cat.png"));
    CHECK(strcmp(att.name, "cat.png") == 0 && att.name_len == 7);
    attachment_set_name_from_path(&att, str_from_cstr("C:\\\\Users\\\\me\\\\doc.txt"));
    CHECK(attachment_name_is_valid(attachment_name(&att)));
    attachment_set_name_from_path(&att, str_from_cstr("/tmp/"));
    CHECK(attachment_name_is_valid(attachment_name(&att)));  // Falls back to "file".
    attachment_set_name_from_path(&att, str_from_cstr("/tmp/.."));
    CHECK(attachment_name_is_valid(attachment_name(&att)));
    attachment_set_name_from_path(&att, str_from_cstr("/x/tab\there.txt"));
    CHECK(attachment_name_is_valid(attachment_name(&att)));
    // Truncation never splits a multi-byte character.
    char path[1 + 2 * 100 + 1] = "/";
    for (size_t i = 0; i < 100; i++) {
        memcpy(&path[1 + 2 * i], "\xC3\xA9", 2);  // 'é', two bytes each.
    }
    path[sizeof(path) - 1] = '\0';
    attachment_set_name_from_path(&att, str_from_cstr(path));
    CHECK(att.name_len <= ATTACH_MAX_NAME_BYTES);
    CHECK(attachment_name_is_valid(attachment_name(&att)));
}

static void test_attachment_validity(void) {
    Attachment att = {0};
    att.size = 10;
    att.kind = ATTACH_KIND_FILE;
    CHECK(attachment_set_name(&att, str_from_cstr("a.bin")));
    CHECK(attachment_is_valid(&att));
    att.size = 0;
    CHECK(!attachment_is_valid(&att));
    att.size = (uint64_t)ATTACH_MAX_BYTES + 1u;
    CHECK(!attachment_is_valid(&att));
    att.size = 10;
    att.width = ATTACH_MAX_DIMENSION + 1u;
    CHECK(!attachment_is_valid(&att));
    att.width = 0;
    CHECK(!attach_kind_is_valid(4));
    CHECK(!attachment_set_name(&att, str_from_cstr("../x")));
    CHECK(strcmp(att.name, "a.bin") == 0);  // Unchanged on refusal.
    char hex[ATTACH_HEX_CHARS + 1];
    memset(att.sha256, 0xAB, sizeof(att.sha256));
    attachment_hex(att.sha256, hex);
    CHECK(strlen(hex) == ATTACH_HEX_CHARS && hex[0] == 'a' && hex[1] == 'b');
}

int main(void) {
    RUN_TEST(test_name_validation);
    RUN_TEST(test_name_from_path_is_sanitised);
    RUN_TEST(test_attachment_validity);
    return test_finish("test_attachment");
}
