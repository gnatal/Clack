#include <string.h>

#include "test_util.h"
#include "ui/input_edit.h"

static InputEdit g_edit;  // Large struct: keep it off the stack.

static bool text_is(const char *expected) {
    return str_equals(input_edit_text(&g_edit), str_from_cstr(expected));
}

// Family (man ZWJ woman ZWJ girl) and a flag: one cluster each.
#define FAMILY "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"
#define FLAG_BR "\xF0\x9F\x87\xA7\xF0\x9F\x87\xB7"
#define THUMB_DARK "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBF"

static void test_graphemes_are_never_split(void) {
    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("a" FAMILY FLAG_BR THUMB_DARK)));
    CHECK(input_edit_move_left(&g_edit) && g_edit.cursor == g_edit.len - 8);  // Whole skin-toned thumb.
    CHECK(input_edit_move_left(&g_edit) && g_edit.cursor == 1 + 18);          // Whole flag.
    CHECK(input_edit_backspace(&g_edit));                                      // Whole family.
    CHECK(text_is("a" FLAG_BR THUMB_DARK) && g_edit.cursor == 1);
    CHECK(input_edit_delete(&g_edit));
    CHECK(text_is("a" THUMB_DARK));
}

static void test_bidi_controls_are_dropped(void) {
    input_edit_clear(&g_edit);
    // U+202E (RIGHT-TO-LEFT OVERRIDE) and U+2066 (LRI) would reorder text.
    CHECK(input_edit_insert(&g_edit, str_from_cstr("ab\xE2\x80\xAE" "cd\xE2\x81\xA6!")));
    CHECK(text_is("abcd!"));
}

static void test_delete_range(void) {
    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("hi :smi")));
    CHECK(input_edit_delete_range(&g_edit, 3, g_edit.cursor));
    CHECK(text_is("hi ") && g_edit.cursor == 3);
    CHECK(!input_edit_delete_range(&g_edit, 3, 3));
    CHECK(input_edit_delete_range(&g_edit, 1, 1000));  // Clamped to the text.
    CHECK(text_is("h") && g_edit.cursor == 1);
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

static bool selection_is(size_t start, size_t end) {
    size_t a = 0;
    size_t b = 0;
    return input_edit_selection(&g_edit, &a, &b) && a == start && b == end;
}

static void test_shift_select_and_collapse(void) {
    input_edit_clear(&g_edit);
    input_edit_insert(&g_edit, str_from_cstr("hello world"));
    CHECK(!input_edit_selection(&g_edit, &(size_t){0}, &(size_t){0}));
    CHECK(input_edit_select_left(&g_edit) && input_edit_select_left(&g_edit));
    CHECK(selection_is(9, 11) && g_edit.cursor == 9 && g_edit.anchor == 11);
    CHECK(input_edit_select_home(&g_edit) && selection_is(0, 11));
    // A plain arrow collapses to the side it points to.
    CHECK(input_edit_move_right(&g_edit) && g_edit.cursor == 11 && g_edit.anchor == 11);
    CHECK(input_edit_select_range(&g_edit, 6, 2) && selection_is(2, 6));
    CHECK(input_edit_move_left(&g_edit) && g_edit.cursor == 2 && g_edit.anchor == 2);
    // Extending back over the anchor flips the direction.
    input_edit_select_range(&g_edit, 4, 4);
    input_edit_select_left(&g_edit);
    input_edit_select_right(&g_edit);
    input_edit_select_right(&g_edit);
    CHECK(selection_is(4, 5) && g_edit.cursor == 5);
    CHECK(input_edit_select_all(&g_edit) && selection_is(0, 11));
    CHECK(input_edit_move_home(&g_edit) && g_edit.anchor == 0 && g_edit.cursor == 0);
}

static void test_typing_replaces_selection(void) {
    input_edit_clear(&g_edit);
    input_edit_insert(&g_edit, str_from_cstr("hello world"));
    input_edit_select_range(&g_edit, 0, 5);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("bye")));
    CHECK(text_is("bye world") && g_edit.cursor == 3 && g_edit.anchor == 3);
    // Invalid input is rejected and keeps the selection.
    input_edit_select_range(&g_edit, 4, 9);
    CHECK(!input_edit_insert(&g_edit, str_make("\xFF", 1)));
    CHECK(text_is("bye world") && selection_is(4, 9));
    // Input that sanitizes to nothing still removes the selection.
    CHECK(input_edit_insert(&g_edit, str_from_cstr("\x01")));
    CHECK(text_is("bye ") && g_edit.cursor == 4);
}

static void test_delete_keys_remove_selection(void) {
    input_edit_clear(&g_edit);
    input_edit_insert(&g_edit, str_from_cstr("a" FAMILY "b"));
    input_edit_select_range(&g_edit, 1, g_edit.len - 1);
    CHECK(input_edit_backspace(&g_edit) && text_is("ab") && g_edit.cursor == 1);
    input_edit_select_range(&g_edit, 0, 1);
    CHECK(input_edit_delete(&g_edit) && text_is("b") && g_edit.cursor == 0 && g_edit.anchor == 0);
    CHECK(!input_edit_delete_selection(&g_edit));
}

static void test_select_range_clamps(void) {
    input_edit_clear(&g_edit);
    input_edit_insert(&g_edit, str_from_cstr("\xC3\xA9t\xC3\xA9"));  // "été": 5 bytes.
    input_edit_select_range(&g_edit, 1, 99);  // Mid code point, past the end.
    CHECK(g_edit.anchor == 0 && g_edit.cursor == 5);
    input_edit_clear(&g_edit);
    CHECK(g_edit.anchor == 0 && g_edit.cursor == 0);
}

static void test_multiline_and_vertical_nav(void) {
    input_edit_clear(&g_edit);
    g_edit.multiline = true;
    CHECK(input_edit_insert(&g_edit, str_from_cstr("first line\r\nsecond\nthird line")));
    CHECK(text_is("first line\nsecond\nthird line"));
    CHECK(input_edit_line_count(&g_edit) == 3u);

    size_t line = 0, col = 0;
    input_edit_line_col(&g_edit, &line, &col);
    CHECK(line == 2u && col == 10u);

    // Move up from col 10 on line 2 -> clamps to col 6 on line 1 ("second").
    CHECK(input_edit_move_up(&g_edit));
    input_edit_line_col(&g_edit, &line, &col);
    CHECK(line == 1u && col == 6u);

    // Move up again -> col 6 on line 0 ("first ").
    CHECK(input_edit_move_up(&g_edit));
    input_edit_line_col(&g_edit, &line, &col);
    CHECK(line == 0u && col == 6u);
    CHECK(!input_edit_move_up(&g_edit));  // Already on top line.

    // Home/End stay on current line in multi-line mode.
    CHECK(input_edit_move_home(&g_edit) && g_edit.cursor == 0u);
    CHECK(input_edit_move_end(&g_edit) && g_edit.cursor == 10u);

    // Shift+Down extends selection across lines.
    CHECK(input_edit_select_down(&g_edit));
    CHECK(selection_is(10u, 17u));  // "\nsecond"
    CHECK(input_edit_move_down(&g_edit));
    input_edit_line_col(&g_edit, &line, &col);
    CHECK(line == 2u);

    // Shift+Enter inserts newline; trimmed strips leading/trailing newlines.
    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("a")));
    CHECK(input_edit_insert_newline(&g_edit));
    CHECK(input_edit_insert(&g_edit, str_from_cstr("b")));
    CHECK(text_is("a\nb"));
    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("\n  hi\n ")));
    CHECK(str_equals(input_edit_trimmed(&g_edit), str_from_cstr("hi")));
    g_edit.multiline = false;
}

static void test_format_toolbar_actions(void) {
    input_edit_clear(&g_edit);
    g_edit.multiline = true;
    CHECK(input_edit_insert(&g_edit, str_from_cstr("hello")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_BOLD));
    CHECK(text_is("**hello**"));

    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("hi")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_ITALIC));
    CHECK(text_is("*hi*"));

    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("old")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_STRIKE));
    CHECK(text_is("~~old~~"));

    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("x=1")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_INLINE_CODE));
    CHECK(text_is("`x=1`"));

    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("int x;")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_CODE_BLOCK));
    CHECK(text_is("```\nint x;\n```"));

    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("one\ntwo")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_QUOTE));
    CHECK(text_is("> one\n> two"));

    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("a\nb")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_BULLET_LIST));
    CHECK(text_is("- a\n- b"));

    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("a\nb")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_NUMBER_LIST));
    CHECK(text_is("1. a\n2. b"));

    input_edit_clear(&g_edit);
    CHECK(input_edit_insert(&g_edit, str_from_cstr("https://example.com")));
    CHECK(input_edit_select_all(&g_edit));
    CHECK(input_edit_apply_format(&g_edit, INPUT_FMT_LINK));
    CHECK(text_is("[link](https://example.com)"));
    g_edit.multiline = false;
}

int main(void) {
    RUN_TEST(test_shift_select_and_collapse);
    RUN_TEST(test_typing_replaces_selection);
    RUN_TEST(test_delete_keys_remove_selection);
    RUN_TEST(test_select_range_clamps);
    RUN_TEST(test_insert_and_cursor_moves);
    RUN_TEST(test_multibyte_editing);
    RUN_TEST(test_rejects_and_sanitizes);
    RUN_TEST(test_capacity_truncates_on_boundary);
    RUN_TEST(test_trimmed);
    RUN_TEST(test_graphemes_are_never_split);
    RUN_TEST(test_bidi_controls_are_dropped);
    RUN_TEST(test_delete_range);
    RUN_TEST(test_multiline_and_vertical_nav);
    RUN_TEST(test_format_toolbar_actions);
    return test_finish("input_edit");
}
