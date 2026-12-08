// Feed text selection: ranges across messages in either drag direction,
// word bounds that never split a grapheme cluster, and copy output.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_util.h"
#include "ui/message_window.h"
#include "ui/selection.h"

#define FAMILY "\U0001F468‍\U0001F469‍\U0001F467‍\U0001F466"

static bool fake_emote(const void *userdata, StrSlice name, uint32_t *out_ref) {
    (void)userdata;
    *out_ref = 1;
    return str_equals(name, str_from_cstr("blobdance"));
}

static RichStyle body_style(void) {
    RichStyle style = {.resolve_emote = fake_emote, .resolve_shortcodes = true};
    return style;
}

static void put(MessageWindow *w, uint64_t id, const char *body) {
    ChatMessageInput m = {0};
    m.id = id;
    m.author_id = 1;
    m.author = str_from_cstr("alice");
    m.body = str_from_cstr(body);
    CHECK(mw_insert(w, &m, MW_TRIM_OLDEST) == MW_INSERTED);
}

static void test_click_selects_nothing(void) {
    FeedSelection sel = {0};
    size_t a = 0;
    size_t b = 0;
    CHECK(selection_is_empty(&sel));
    selection_begin(&sel, 5, 3, 3);
    CHECK(sel.is_active && sel.is_dragging);
    CHECK(selection_is_empty(&sel));
    CHECK(!selection_range(&sel, 5, 10, &a, &b));
}

static void test_range_within_one_message(void) {
    FeedSelection sel = {0};
    size_t a = 0;
    size_t b = 0;
    selection_begin(&sel, 5, 2, 2);
    selection_extend(&sel, (TextPos){5, 7});
    CHECK(selection_range(&sel, 5, 10, &a, &b) && a == 2 && b == 7);
    // Dragging backwards gives the same range.
    selection_begin(&sel, 5, 7, 7);
    selection_extend(&sel, (TextPos){5, 2});
    CHECK(selection_range(&sel, 5, 10, &a, &b) && a == 2 && b == 7);
    CHECK(!selection_range(&sel, 4, 10, &a, &b));
    CHECK(!selection_range(&sel, 6, 10, &a, &b));
}

static void test_range_across_messages(void) {
    FeedSelection sel = {0};
    size_t a = 0;
    size_t b = 0;
    selection_begin(&sel, 30, 4, 4);  // Drag upwards from message 30 into 10.
    selection_extend(&sel, (TextPos){10, 6});
    CHECK(selection_range(&sel, 10, 8, &a, &b) && a == 6 && b == 8);   // Tail of the first.
    CHECK(selection_range(&sel, 20, 12, &a, &b) && a == 0 && b == 12); // Whole middle.
    CHECK(selection_range(&sel, 30, 9, &a, &b) && a == 0 && b == 4);   // Head of the last.
    CHECK(!selection_range(&sel, 40, 9, &a, &b));
    // A stale offset past a (shorter) body is clamped, never out of bounds.
    CHECK(selection_range(&sel, 30, 2, &a, &b) && a == 0 && b == 2);
    CHECK(!selection_range(&sel, 10, 3, &a, &b));
}

static void test_clear_resets(void) {
    FeedSelection sel = {0};
    selection_begin(&sel, 1, 0, 4);
    selection_clear(&sel);
    CHECK(!sel.is_active && !sel.is_dragging && selection_is_empty(&sel));
    // Extending without an active selection does nothing.
    selection_extend(&sel, (TextPos){1, 3});
    CHECK(selection_is_empty(&sel));
}

static void test_word_bounds(void) {
    StrSlice text = str_from_cstr("hello brave  world");
    size_t a = 0;
    size_t b = 0;
    selection_word_bounds(text, 8, &a, &b);
    CHECK(a == 6 && b == 11);  // "brave"
    selection_word_bounds(text, 0, &a, &b);
    CHECK(a == 0 && b == 5);   // "hello"
    selection_word_bounds(text, text.len, &a, &b);
    CHECK(a == 13 && b == text.len);  // End of text: the last word.
    selection_word_bounds(text, 12, &a, &b);
    CHECK(a == 11 && b == 13);  // Between words: the whitespace run.
    selection_word_bounds(str_from_cstr(""), 0, &a, &b);
    CHECK(a == 0 && b == 0);
}

static void test_word_bounds_keep_clusters_whole(void) {
    StrSlice text = str_from_cstr("hi " FAMILY "x yo");
    size_t a = 0;
    size_t b = 0;
    selection_word_bounds(text, 5, &a, &b);  // Inside the family ZWJ sequence.
    CHECK(a == 3 && b == text.len - 3);      // FAMILY + "x", nothing split.
}

static void test_copy_text(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    put(&w, 10, "first line");
    put(&w, 20, "middle " FAMILY);
    put(&w, 30, "last one");
    FeedSelection sel = {0};
    RichStyle style = body_style();
    char *text = NULL;
    size_t len = 0;
    CHECK(selection_copy_text(&sel, &w, &style, &text, &len) == ERR_NOT_FOUND && text == NULL);

    selection_begin(&sel, 30, 4, 4);
    selection_extend(&sel, (TextPos){10, 6});
    CHECK(selection_copy_text(&sel, &w, &style, &text, &len) == ERR_OK);
    const char *expected = "line\nmiddle " FAMILY "\nlast";
    CHECK(text != NULL && len == strlen(expected) && strcmp(text, expected) == 0);
    free(text);
    text = NULL;

    // Messages scrolled out of the window simply stop contributing.
    selection_begin(&sel, 20, 0, 0);
    selection_extend(&sel, (TextPos){99, 3});
    CHECK(selection_copy_text(&sel, &w, &style, &text, &len) == ERR_OK);
    expected = "middle " FAMILY "\nlast one";
    CHECK(text != NULL && strcmp(text, expected) == 0);
    free(text);
    text = NULL;
    mw_destroy(&w);
}

static char *copy_of(const char *body, size_t start, size_t end) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    put(&w, 7, body);
    FeedSelection sel = {0};
    selection_begin(&sel, 7, (uint32_t)start, (uint32_t)end);
    RichStyle style = body_style();
    char *text = NULL;
    size_t len = 0;
    CHECK(selection_copy_text(&sel, &w, &style, &text, &len) == ERR_OK);
    CHECK(text != NULL && strlen(text) == len);
    mw_destroy(&w);
    return text;
}

static bool copies_as(const char *body, size_t start, size_t end, const char *expected) {
    char *text = copy_of(body, start, end);
    bool is_equal = text != NULL && strcmp(text, expected) == 0;
    if (!is_equal) {
        fprintf(stderr, "    copied [%s], expected [%s]\n", text ? text : "(null)", expected);
    }
    free(text);
    text = NULL;
    return is_equal;
}

// Copy gives what is on screen: emoji, not the shortcodes they were sent as.
static void test_copy_expands_shortcodes(void) {
    const char *body = "hi :smile: there";
    CHECK(copies_as(body, 0, strlen(body), "hi \U0001F604 there"));
    CHECK(copies_as(body, 3, 10, "\U0001F604"));
    // A range touching part of a shortcode takes the whole emoji, as the
    // highlight does.
    CHECK(copies_as(body, 5, 13, "\U0001F604 th"));
    // Unknown names and custom emotes stay as typed.
    CHECK(copies_as("a :nope: b", 0, 10, "a :nope: b"));
    CHECK(copies_as(":blobdance: x", 0, 13, ":blobdance: x"));
    // The emote consumes its colons, so "smile:" after it is plain text
    // (exactly as the layout tokenizes it).
    CHECK(copies_as(":blobdance:smile:", 0, 17, ":blobdance:smile:"));
    CHECK(copies_as("x:smile:", 0, 8, "x\U0001F604"));
}

int main(void) {
    RUN_TEST(test_click_selects_nothing);
    RUN_TEST(test_range_within_one_message);
    RUN_TEST(test_range_across_messages);
    RUN_TEST(test_clear_resets);
    RUN_TEST(test_word_bounds);
    RUN_TEST(test_word_bounds_keep_clusters_whole);
    RUN_TEST(test_copy_text);
    RUN_TEST(test_copy_expands_shortcodes);
    return test_finish("test_selection");
}
