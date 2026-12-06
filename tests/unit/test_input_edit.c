#include <string.h>

#include "test_util.h"
#include "ui/input_edit.h"

static InputEdit g_edit;  // Large struct: keep it off the stack.

static bool text_is(const char *expected) {
    return str_equals(input_edit_text(&g_edit), str_from_cstr(expected));
}

static void test_insert_and_cursor_moves(void) {
    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("hllo")));
    CHECK(input_edit_move_home(&g_edit));
    CHECK(input_edit_move_right(&g_edit));
    CHECK(input_edit_insert(&g_edit, str_from_cstr("e")));
    CHECK(text_is("hello") && g_edit.cursor == 2);
    CHECK(input_edit_move_end(&g_edit) && g_edit.cursor == 5);
    CHECK(!input_edit_move_right(&g_edit));
}

static void test_multibyte_editing(void) {
    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("a\xC3\xA1\xF0\x9F\x98\x80")));  // a á 😀
    CHECK(g_edit.len == 7);
    CHECK(input_edit_move_left(&g_edit) && g_edit.cursor == 3);  // Skips whole emoji.
    CHECK(input_edit_backspace(&g_edit));                         // Removes 'á' (2 bytes).
    CHECK(text_is("a\xF0\x9F\x98\x80") && g_edit.cursor == 1);
    CHECK(input_edit_delete(&g_edit));                            // Removes the emoji.
    CHECK(text_is("a") && g_edit.cursor == 1);
    CHECK(!input_edit_delete(&g_edit));
    CHECK(input_edit_backspace(&g_edit) && text_is(""));
    CHECK(!input_edit_backspace(&g_edit));
}

static void test_rejects_and_sanitizes(void) {
    input_edit_clear(&g_edit);
    CHECK(!input_edit_insert(&g_edit, str_make("\xC0\xAF", 2)));  // Invalid UTF-8.
    CHECK(input_edit_insert(&g_edit, str_from_cstr("line1\r\nline2\x1b[0m\tend")));
    CHECK(text_is("line1  line2[0m end"));
}

static void test_capacity_truncates_on_boundary(void) {
    input_edit_clear(&g_edit);
    static char filler[INPUT_EDIT_MAX_BYTES - 1];
    memset(filler, 'x', sizeof(filler));
    CHECK(input_edit_insert(&g_edit, str_make(filler, sizeof(filler))));
    // One byte of room left: a 4-byte emoji must not be split.
    CHECK(!input_edit_insert(&g_edit, str_from_cstr("\xF0\x9F\x98\x80")));
    CHECK(g_edit.len == INPUT_EDIT_MAX_BYTES - 1);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("yz")));
    CHECK(g_edit.len == INPUT_EDIT_MAX_BYTES);
    CHECK(g_edit.text[g_edit.len] == '\0');
    CHECK(utf8_is_valid(g_edit.text, g_edit.len));
}

static void test_trimmed(void) {
    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("   hi there  ")));
    CHECK(str_equals(input_edit_trimmed(&g_edit), str_from_cstr("hi there")));
    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("    ")));
    CHECK(input_edit_trimmed(&g_edit).len == 0);
}

int main(void) {
    RUN_TEST(test_insert_and_cursor_moves);
    RUN_TEST(test_multibyte_editing);
    RUN_TEST(test_rejects_and_sanitizes);
    RUN_TEST(test_capacity_truncates_on_boundary);
    RUN_TEST(test_trimmed);
    return test_finish("input_edit");
}
