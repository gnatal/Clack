#include <string.h>

#include "core/profile.h"
#include "core/str.h"
#include "test_util.h"

static bool valid(const char *bytes, size_t len) {
    return utf8_is_valid(bytes, len);
}

static void test_utf8_accepts_well_formed(void) {
    CHECK(valid("", 0));
    CHECK(valid("hello", 5));
    CHECK(valid("ol\xC3\xA1", 4));                   // olá
    CHECK(valid("\xE2\x82\xAC", 3));                 // €
    CHECK(valid("\xF0\x9F\x98\x80", 4));             // 😀
    CHECK(valid("\xF4\x8F\xBF\xBF", 4));             // U+10FFFF
}

static void test_utf8_rejects_malformed(void) {
    CHECK(!valid("\x80", 1));                        // Lone continuation byte.
    CHECK(!valid("\xC0\xAF", 2));                    // Overlong '/'.
    CHECK(!valid("\xC1\xBF", 2));                    // Overlong.
    CHECK(!valid("\xE0\x80\xAF", 3));                // Overlong 3-byte.
    CHECK(!valid("\xF0\x80\x80\xAF", 4));            // Overlong 4-byte.
    CHECK(!valid("\xED\xA0\x80", 3));                // UTF-16 surrogate.
    CHECK(!valid("\xF4\x90\x80\x80", 4));            // > U+10FFFF.
    CHECK(!valid("\xF5\x80\x80\x80", 4));            // Invalid lead byte.
    CHECK(!valid("\xFF", 1));
    CHECK(!valid("\xE2\x82", 2));                    // Truncated.
    CHECK(!valid("\xF0\x9F\x98", 3));                // Truncated.
    CHECK(!valid("ab\xC3", 3));                      // Truncated at end.
    CHECK(!valid("\xC3\x28", 2));                    // Bad continuation.
    CHECK(!utf8_is_valid(NULL, 3));
}

static void test_boundaries(void) {
    const char *text = "a\xC3\xA1" "b\xF0\x9F\x98\x80";  // a á b 😀  (8 bytes)
    size_t len = strlen(text);
    CHECK(len == 8);
    CHECK(utf8_next_boundary(text, len, 0) == 1);
    CHECK(utf8_next_boundary(text, len, 1) == 3);
    CHECK(utf8_next_boundary(text, len, 3) == 4);
    CHECK(utf8_next_boundary(text, len, 4) == 8);
    CHECK(utf8_next_boundary(text, len, 8) == 8);
    CHECK(utf8_prev_boundary(text, len, 8) == 4);
    CHECK(utf8_prev_boundary(text, len, 4) == 3);
    CHECK(utf8_prev_boundary(text, len, 3) == 1);
    CHECK(utf8_prev_boundary(text, len, 1) == 0);
    CHECK(utf8_prev_boundary(text, len, 0) == 0);
    CHECK(utf8_floor_boundary(text, len, 2) == 1);   // Inside 'á'.
    CHECK(utf8_floor_boundary(text, len, 6) == 4);   // Inside the emoji.
    CHECK(utf8_floor_boundary(text, len, 100) == len);
}

static void test_control_chars(void) {
    CHECK(!str_has_control_chars(str_from_cstr("plain text"), false));
    CHECK(str_has_control_chars(str_from_cstr("bell\a"), true));
    CHECK(str_has_control_chars(str_from_cstr("esc\x1b[31m"), true));
    CHECK(str_has_control_chars(str_from_cstr("del\x7f"), true));
    CHECK(!str_has_control_chars(str_from_cstr("line\nnext\ttab"), true));
    CHECK(str_has_control_chars(str_from_cstr("line\nnext"), false));
    CHECK(str_has_control_chars(str_make("nul\0byte", 8), true));
}

static void test_slices(void) {
    CHECK(str_from_cstr(NULL).len == 0);
    CHECK(str_equals(str_from_cstr("abc"), str_make("abcdef", 3)));
    CHECK(!str_equals(str_from_cstr("abc"), str_from_cstr("abd")));
    CHECK(str_equals(str_make(NULL, 0), str_from_cstr("")));
}

// Reset codes are read from a screen and typed by hand: case, dashes,
// spaces and the look-alikes O/I/L are forgiven; anything else is refused.
static void test_reset_code_normalize(void) {
    char out[RESET_CODE_CHARS + 1];
    CHECK(reset_code_normalize(str_from_cstr("7drhs-rw4y0-kwn3p-eg4z8"), out));
    CHECK(strcmp(out, "7DRHSRW4Y0KWN3PEG4Z8") == 0);
    CHECK(reset_code_is_valid(str_make(out, RESET_CODE_CHARS)));
    CHECK(reset_code_normalize(str_from_cstr(" Oooo0 IiLl1 22222 33333 "), out));
    CHECK(strcmp(out, "00000111112222233333") == 0);

    CHECK(!reset_code_normalize(str_from_cstr("7DRHS-RW4Y0-KWN3P-EG4Z"), out));    // 19 symbols.
    CHECK(!reset_code_normalize(str_from_cstr("7DRHS-RW4Y0-KWN3P-EG4Z88"), out));  // 21 symbols.
    CHECK(!reset_code_normalize(str_from_cstr("UDRHS-RW4Y0-KWN3P-EG4Z8"), out));   // U is not used.
    CHECK(!reset_code_normalize(str_from_cstr("7DRHS_RW4Y0-KWN3P-EG4Z8"), out));
    CHECK(!reset_code_normalize(str_from_cstr(""), out));

    CHECK(!reset_code_is_valid(str_from_cstr("7drhsrw4y0kwn3peg4z8")));  // Canonical form only.
    CHECK(!reset_code_is_valid(str_from_cstr("7DRHSRW4Y0KWN3PEG4Z")));
}

int main(void) {
    RUN_TEST(test_utf8_accepts_well_formed);
    RUN_TEST(test_utf8_rejects_malformed);
    RUN_TEST(test_boundaries);
    RUN_TEST(test_control_chars);
    RUN_TEST(test_slices);
    RUN_TEST(test_reset_code_normalize);
    return test_finish("str");
}
