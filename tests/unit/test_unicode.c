// Grapheme clusters, emoji detection, bidi classes and the display
// sanitizer (Part 4: "Unicode spoofing & rendering DoS").

#include <string.h>

#include "core/emoji_data.h"
#include "core/unicode.h"
#include "test_util.h"

static size_t count_clusters(const char *text) {
    size_t len = strlen(text);
    size_t count = 0;
    size_t pos = 0;
    while (pos < len) {
        size_t next = unicode_next_grapheme(text, len, pos);
        if (next <= pos) {
            return 9999;  // No progress: a bug.
        }
        pos = next;
        count++;
    }
    return count;
}

static bool is_one_cluster(const char *text) {
    return count_clusters(text) == 1;
}

static void test_decode_encode(void) {
    const char *text = "aé€\U0001F600";
    size_t len = strlen(text);
    uint32_t expected[] = {'a', 0xE9, 0x20AC, 0x1F600};
    size_t pos = 0;
    for (size_t i = 0; i < 4; i++) {
        uint32_t cp = 0;
        size_t n = utf8_decode(text, len, pos, &cp);
        CHECK(cp == expected[i]);
        char buf[4];
        CHECK(utf8_encode(cp, buf) == n);
        CHECK(memcmp(buf, &text[pos], n) == 0);
        pos += n;
    }
    uint32_t cp = 1;
    CHECK(utf8_decode(text, len, len, &cp) == 0);
}

static void test_emoji_sequences_are_single_clusters(void) {
    CHECK(is_one_cluster("\U0001F468‍\U0001F469‍\U0001F467‍\U0001F466"));  // Family.
    CHECK(is_one_cluster("\U0001F44D\U0001F3FD"));                                       // Skin tone.
    CHECK(is_one_cluster("\U0001F1E7\U0001F1F7"));                                       // Flag.
    CHECK(is_one_cluster("1️⃣"));                                              // Keycap.
    CHECK(is_one_cluster("❤️‍\U0001F525"));                               // Heart on fire.
    CHECK(is_one_cluster("\U0001F3F4\U000E0067\U000E0062\U000E0065\U000E006E\U000E0067\U000E007F"));
    // Kiss with two skin tones: 10 code points, still one cluster.
    CHECK(is_one_cluster("\U0001F469\U0001F3FB‍❤️‍\U0001F48B‍\U0001F468\U0001F3FC"));
    // Three regional indicators: a flag and a lone indicator.
    CHECK(count_clusters("\U0001F1E7\U0001F1F7\U0001F1FA") == 2);
    // Two flags back to back stay two flags.
    CHECK(count_clusters("\U0001F1E7\U0001F1F7\U0001F1FA\U0001F1F8") == 2);
    // A ZWJ followed by a letter does not glue them.
    CHECK(count_clusters("a‍b") == 2);
}

static void test_text_clusters(void) {
    CHECK(count_clusters("é") == 1);         // e + combining acute.
    CHECK(count_clusters("\r\n") == 1);
    CHECK(count_clusters("ab") == 2);
    CHECK(count_clusters("각") == 1);  // Hangul jamo L V T.
    CHECK(count_clusters("각") == 1);        // LV syllable + T.
    CHECK(count_clusters("कि") == 1);        // Devanagari ka + vowel sign i.
    CHECK(count_clusters("שָׁ") == 1);  // Hebrew shin + points.
}

static void test_prev_grapheme(void) {
    const char *text = "a\U0001F44D\U0001F3FDb";
    size_t len = strlen(text);
    CHECK(unicode_prev_grapheme(text, len, len) == len - 1);
    CHECK(unicode_prev_grapheme(text, len, len - 1) == 1);  // Skips the whole thumbs-up.
    CHECK(unicode_prev_grapheme(text, len, 1) == 0);
    CHECK(unicode_prev_grapheme(text, len, 0) == 0);
}

static void test_cluster_is_emoji(void) {
    CHECK(unicode_cluster_is_emoji(str_from_cstr("\U0001F600")));
    CHECK(unicode_cluster_is_emoji(str_from_cstr("❤️")));
    CHECK(!unicode_cluster_is_emoji(str_from_cstr("❤")));            // Text presentation.
    CHECK(!unicode_cluster_is_emoji(str_from_cstr("\U0001F600︎")));  // Forced text.
    CHECK(unicode_cluster_is_emoji(str_from_cstr("\U0001F1E7\U0001F1F7")));
    CHECK(!unicode_cluster_is_emoji(str_from_cstr("\U0001F1E7")));        // Lone indicator.
    CHECK(unicode_cluster_is_emoji(str_from_cstr("#️⃣")));
    CHECK(!unicode_cluster_is_emoji(str_from_cstr("1")));
    CHECK(!unicode_cluster_is_emoji(str_from_cstr("©")));            // (c) as text.
    CHECK(!unicode_cluster_is_emoji(str_from_cstr("a")));
    CHECK(!unicode_cluster_is_emoji(str_make("", 0)));
}

static void test_bidi_classes(void) {
    CHECK(unicode_bidi_class('a') == BIDI_LTR);
    CHECK(unicode_bidi_class(0x05D0) == BIDI_RTL);   // Alef (Hebrew).
    CHECK(unicode_bidi_class(0x0627) == BIDI_RTL);   // Alef (Arabic).
    CHECK(unicode_bidi_class('7') == BIDI_NUMBER);
    CHECK(unicode_bidi_class(0x0663) == BIDI_NUMBER);
    CHECK(unicode_bidi_class(' ') == BIDI_NEUTRAL);
    CHECK(unicode_bidi_class(0x1F600) == BIDI_NEUTRAL);
    CHECK(unicode_bidi_class(0x4E2D) == BIDI_LTR);   // CJK.
    CHECK(unicode_bidi_class_of(str_from_cstr("(שלום)")) == BIDI_RTL);
    CHECK(unicode_bidi_class_of(str_from_cstr("1,234.5")) == BIDI_NUMBER);
    CHECK(unicode_bidi_class_of(str_from_cstr("...")) == BIDI_NEUTRAL);
    CHECK(unicode_bidi_class_of(str_from_cstr("xא")) == BIDI_LTR);
}

static void test_sanitize_strips_bidi_controls(void) {
    // "Trojan Source"-style: an RLO makes "txt.exe" look like "exe.txt".
    const char *spoof = "invoice" "\xE2\x80\xAE" "txt.exe";
    char out[64];
    size_t n = unicode_sanitize(str_from_cstr(spoof), out, sizeof(out));
    CHECK(n == strlen("invoicetxt.exe") && memcmp(out, "invoicetxt.exe", n) == 0);
    CHECK(unicode_needs_sanitize(str_from_cstr(spoof)));
    const char *isolates = "\xE2\x81\xA6" "a" "\xE2\x81\xA7" "b" "\xE2\x81\xA8" "c" "\xE2\x81\xA9" "\xE2\x80\x8E" "\xE2\x80\x8F" "\xD8\x9C";
    n = unicode_sanitize(str_from_cstr(isolates), out, sizeof(out));
    CHECK(n == 3 && memcmp(out, "abc", 3) == 0);
    CHECK(!unicode_needs_sanitize(str_from_cstr("plain שלום text")));
}

static void test_sanitize_caps_combining_marks(void) {
    // "Zalgo": 200 combining marks on one letter.
    char zalgo[1 + 200 * 2 + 1];
    zalgo[0] = 'Z';
    for (size_t i = 0; i < 200; i++) {
        zalgo[1 + i * 2] = (char)0xCC;
        zalgo[2 + i * 2] = (char)(0x80 + (i % 0x30));  // U+0300..U+032F.
    }
    zalgo[sizeof(zalgo) - 1] = '\0';
    char out[sizeof(zalgo)];
    size_t n = unicode_sanitize(str_from_cstr(zalgo), out, sizeof(out));
    CHECK(n == 1 + UNICODE_MAX_MARKS_PER_CLUSTER * 2u);
    CHECK(utf8_is_valid(out, n));

    // Legit text keeps its marks.
    const char *vietnamese = "Việt Nam ế";
    n = unicode_sanitize(str_from_cstr(vietnamese), out, sizeof(out));
    CHECK(n == strlen(vietnamese));
}

static void test_sanitize_caps_long_zwj_chains(void) {
    // 100 faces joined by ZWJ are one cluster; it is cut to the cap.
    char chain[100 * 7 + 1];
    size_t len = 0;
    for (size_t i = 0; i < 100; i++) {
        memcpy(&chain[len], "\U0001F600‍", 7);
        len += 7;
    }
    chain[len] = '\0';
    char out[sizeof(chain)];
    size_t n = unicode_sanitize(str_make(chain, len), out, sizeof(out));
    size_t cps = 0;
    for (size_t pos = 0; pos < n; cps++) {
        uint32_t cp = 0;
        pos += utf8_decode(out, n, pos, &cp);
    }
    CHECK(cps == UNICODE_MAX_CLUSTER_CODEPOINTS);
    // Standard sequences are untouched.
    const char *kiss = "\U0001F469\U0001F3FB‍❤️‍\U0001F48B‍\U0001F468\U0001F3FC";
    CHECK(!unicode_needs_sanitize(str_from_cstr(kiss)));
}

static void test_sanitize_truncates_on_boundaries(void) {
    char out[5];
    size_t n = unicode_sanitize(str_from_cstr("ab\U0001F600"), out, sizeof(out));
    CHECK(n == 2);  // 2 + 4 bytes do not fit in 5: the emoji is dropped whole.
    n = unicode_sanitize(str_from_cstr(" x"), out, sizeof(out));
    CHECK(n == 2 && out[0] == '\n' && out[1] == 'x');
}

static void test_break_anywhere(void) {
    CHECK(unicode_is_break_anywhere(0x4E2D));
    CHECK(unicode_is_break_anywhere(0x3042));
    CHECK(!unicode_is_break_anywhere('a'));
    CHECK(!unicode_is_break_anywhere(0xAC00));  // Hangul keeps words together.
}

// --- Emoji table -------------------------------------------------------------

static void test_emoji_table_entries_are_valid(void) {
    size_t count = emoji_count();
    CHECK(count > 300);
    for (size_t i = 0; i < count; i++) {
        const EmojiInfo *e = emoji_at(i);
        StrSlice glyph = str_from_cstr(e->utf8);
        bool is_ok = emoji_name_is_valid(str_from_cstr(e->name)) && utf8_is_valid(glyph.ptr, glyph.len) &&
                     is_one_cluster(e->utf8) && unicode_cluster_is_emoji(glyph) &&
                     !unicode_needs_sanitize(glyph);
        if (!is_ok) {
            fprintf(stderr, "  bad emoji entry %zu: %s\n", i, e->name);
        }
        CHECK(is_ok);
        CHECK(e->category < EMOJI_CAT_COUNT);
        // Names are unique: looking one up finds this very entry.
        CHECK(emoji_find(str_from_cstr(e->name)) == (int32_t)i);
    }
    CHECK(emoji_at(count) == NULL);
}

static void test_emoji_lookup(void) {
    int32_t smile = emoji_find(str_from_cstr("smile"));
    CHECK(smile >= 0 && strcmp(emoji_at((size_t)smile)->utf8, "\U0001F604") == 0);
    CHECK(emoji_find(str_from_cstr("+1")) >= 0);
    CHECK(emoji_find(str_from_cstr("no_such_emoji")) == -1);
    CHECK(emoji_find(str_from_cstr("Smile")) == -1);   // Names are lowercase.
    CHECK(emoji_find(str_from_cstr("sm ile")) == -1);
    CHECK(emoji_find(str_make("smilex", 5)) == smile);  // Length-tracked.
    CHECK(!emoji_name_is_valid(str_from_cstr("")));
    CHECK(!emoji_name_is_valid(str_from_cstr("abcdefghijklmnopqrstuvwxyz0123456")));  // 33.
    CHECK(emoji_name_is_valid(str_from_cstr("flag-br")));
    CHECK(strcmp(emoji_category_label(EMOJI_CAT_FLAGS), "Flags") == 0);
}

static void test_uax9_bidi_types_and_mirrors(void) {
    CHECK(unicode_bidi_type('A') == BIDI_T_L);
    CHECK(unicode_bidi_type(0x05D0) == BIDI_T_R);   // Hebrew Alef.
    CHECK(unicode_bidi_type(0x0627) == BIDI_T_AL);  // Arabic Alef.
    CHECK(unicode_bidi_type('5') == BIDI_T_EN);
    CHECK(unicode_bidi_type(0x0665) == BIDI_T_AN);  // Arabic-Indic 5.
    CHECK(unicode_bidi_type('-') == BIDI_T_ES);
    CHECK(unicode_bidi_type('$') == BIDI_T_ET);
    CHECK(unicode_bidi_type('.') == BIDI_T_CS);
    CHECK(unicode_bidi_type(0x0301) == BIDI_T_NSM);
    CHECK(unicode_bidi_type(' ') == BIDI_T_WS);
    CHECK(unicode_bidi_type('\t') == BIDI_T_S);
    CHECK(unicode_bidi_type('\n') == BIDI_T_B);
    CHECK(unicode_bidi_type('(') == BIDI_T_ON);

    CHECK(unicode_bidi_mirror('(') == ')');
    CHECK(unicode_bidi_mirror(')') == '(');
    CHECK(unicode_bidi_mirror('[') == ']');
    CHECK(unicode_bidi_mirror('a') == 0u);

    uint32_t match = 0;
    bool is_open = false;
    CHECK(unicode_bidi_bracket_pair('(', &match, &is_open) && match == ')' && is_open);
    CHECK(unicode_bidi_bracket_pair(']', &match, &is_open) && match == '[' && !is_open);
    CHECK(!unicode_bidi_bracket_pair('x', &match, &is_open));
}

int main(void) {
    RUN_TEST(test_decode_encode);
    RUN_TEST(test_emoji_sequences_are_single_clusters);
    RUN_TEST(test_text_clusters);
    RUN_TEST(test_prev_grapheme);
    RUN_TEST(test_cluster_is_emoji);
    RUN_TEST(test_bidi_classes);
    RUN_TEST(test_sanitize_strips_bidi_controls);
    RUN_TEST(test_sanitize_caps_combining_marks);
    RUN_TEST(test_sanitize_caps_long_zwj_chains);
    RUN_TEST(test_sanitize_truncates_on_boundaries);
    RUN_TEST(test_break_anywhere);
    RUN_TEST(test_emoji_table_entries_are_valid);
    RUN_TEST(test_emoji_lookup);
    RUN_TEST(test_uax9_bidi_types_and_mirrors);
    return test_finish("unicode");
}
