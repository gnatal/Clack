// Rich text layout (Part 4 "Text shaping" tests): emoji clusters are never
// split by wrapping, long words break at grapheme boundaries, mixed RTL/LTR
// lines are ordered and aligned correctly, and :shortcodes: resolve.

#include <string.h>

#include "core/arena.h"
#include "core/emoji_data.h"
#include "core/str.h"
#include "core/unicode.h"
#include "ui/rich_text.h"
#include "test_util.h"

#define HE_SHALOM "שלום"  // Hebrew "shalom".
#define HE_OLAM   "עולם"  // Hebrew "olam".
#define FAMILY    "\U0001F468‍\U0001F469‍\U0001F467‍\U0001F466"
#define THUMB_MED "\U0001F44D\U0001F3FD"

// Fake font: every code point is 10 units wide.
static float fake_measure(const void *userdata, StrSlice text) {
    (void)userdata;
    float w = 0.0f;
    size_t pos = 0;
    uint32_t cp = 0;
    size_t n = 0;
    while ((n = utf8_decode(text.ptr, text.len, pos, &cp)) > 0) {
        w += 10.0f;
        pos += n;
    }
    return w;
}

static bool fake_emote(const void *userdata, StrSlice name, uint32_t *out_ref) {
    (void)userdata;
    if (str_equals(name, str_from_cstr("party_parrot"))) {
        *out_ref = 7;
        return true;
    }
    return false;
}

static RichStyle style_default(void) {
    RichStyle style = {
        .measure = fake_measure,
        .resolve_emote = fake_emote,
        .line_height = 20.0f,
        .emoji_size = 16.0f,
        .jumbo_size = 32.0f,
        .resolve_shortcodes = true,
        .allow_jumbo = true,
    };
    return style;
}

static Arena g_arena;

static RichLayout layout_of(const char *text, float width) {
    RichStyle style = style_default();
    RichLayout out = {0};
    arena_reset(&g_arena);
    ErrCode err = rich_text_layout(str_from_cstr(text), width, &style, &g_arena, &out);
    CHECK(err == ERR_OK);
    return out;
}

static bool run_is(const RichRun *run, const char *text) {
    return str_equals(run->text, str_from_cstr(text));
}

// Runs drawn with glyphs (skipping undrawn whitespace).
static size_t drawn_runs(const RichLayout *l, const RichRun **out, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; i < l->count && n < cap; i++) {
        if (l->runs[i].kind != RICH_RUN_SPACE) {
            out[n++] = &l->runs[i];
        }
    }
    return n;
}

static void test_plain_wrap_and_merge(void) {
    RichLayout l = layout_of("hello world foo", 120.0f);
    CHECK(l.line_count == 2);
    CHECK(l.count == 2);
    CHECK(run_is(&l.runs[0], "hello world "));  // One merged draw for line 1.
    CHECK(run_is(&l.runs[1], "foo"));
    CHECK(l.runs[1].y == 20.0f && l.runs[1].x == 0.0f);
    CHECK(l.height == 40.0f);
    CHECK(l.width == 120.0f);  // "hello world " incl. the hanging space.
}

static void test_newlines_and_empty_lines(void) {
    RichLayout l = layout_of("a\n\nb", 500.0f);
    CHECK(l.line_count == 3);
    CHECK(l.height == 60.0f);
    CHECK(l.count == 2);
    CHECK(l.runs[1].y == 40.0f);
}

static void test_zwj_emoji_never_split(void) {
    // Narrow enough that every glyph wraps: each emoji run must be whole.
    const char *text = "a" FAMILY THUMB_MED "\U0001F1E7\U0001F1F7b";
    RichLayout l = layout_of(text, 12.0f);
    size_t emoji = 0;
    for (size_t i = 0; i < l.count; i++) {
        if (l.runs[i].kind == RICH_RUN_EMOJI) {
            emoji++;
            CHECK(unicode_next_grapheme(l.runs[i].text.ptr, l.runs[i].text.len, 0) == l.runs[i].text.len);
            CHECK(unicode_cluster_is_emoji(l.runs[i].text));
        }
    }
    CHECK(emoji == 3);
    CHECK(run_is(&l.runs[1], FAMILY));
    CHECK(run_is(&l.runs[2], THUMB_MED));
}

static void test_long_word_breaks_on_graphemes(void) {
    // "e" + combining acute, eight times: 16 code points, 8 clusters (20 wide each).
    const char *text = "éééééééé";
    RichLayout l = layout_of(text, 50.0f);
    CHECK(l.line_count == 4);
    for (size_t i = 0; i < l.count; i++) {
        StrSlice t = l.runs[i].text;
        CHECK(t.len == 6);  // Two whole clusters per line.
        CHECK(memcmp(t.ptr + t.len - 2, "\xCC\x81", 2) == 0);  // Ends on the mark.
        CHECK(l.runs[i].w <= 50.0f);
    }
    // A single cluster wider than the line still makes progress.
    RichLayout one = layout_of("abc", 5.0f);
    CHECK(one.line_count == 3);
}

static void test_rtl_paragraph_order_and_alignment(void) {
    RichLayout l = layout_of(HE_SHALOM " " HE_OLAM, 200.0f);
    const RichRun *runs[8];
    size_t n = drawn_runs(&l, runs, 8);
    CHECK(n == 2);
    CHECK(run_is(runs[0], HE_OLAM));    // Second word is visually first (left).
    CHECK(run_is(runs[1], HE_SHALOM));
    CHECK(runs[0]->is_rtl && runs[1]->is_rtl);
    CHECK(runs[0]->x == 200.0f - 90.0f);  // Right-aligned: 4 + 1 + 4 code points.
    CHECK(runs[1]->x + runs[1]->w == 200.0f);
    CHECK(l.width == 200.0f);
}

static void test_mixed_ltr_paragraph(void) {
    RichLayout l = layout_of("hello " HE_SHALOM " " HE_OLAM " world", 1000.0f);
    const RichRun *runs[8];
    size_t n = drawn_runs(&l, runs, 8);
    CHECK(n == 4);
    CHECK(run_is(runs[0], "hello "));
    CHECK(run_is(runs[1], HE_OLAM));
    CHECK(run_is(runs[2], HE_SHALOM));
    CHECK(run_is(runs[3], " world"));  // The space joins the Latin run.
    CHECK(runs[0]->x == 0.0f);
    for (size_t i = 1; i < n; i++) {
        CHECK(runs[i]->x >= runs[i - 1]->x + runs[i - 1]->w);  // Left to right, no overlap.
    }
}

static void test_numbers_in_rtl(void) {
    // In an RTL paragraph, "123" stays one left-to-right word between them.
    RichLayout l = layout_of(HE_SHALOM " 123 " HE_OLAM, 1000.0f);
    const RichRun *runs[8];
    size_t n = drawn_runs(&l, runs, 8);
    CHECK(n == 3);
    CHECK(run_is(runs[0], HE_OLAM));
    CHECK(run_is(runs[1], "123"));
    CHECK(!runs[1]->is_rtl);
    CHECK(run_is(runs[2], HE_SHALOM));
    // Latin text then digits: plain left to right.
    RichLayout ltr = layout_of("abc 123", 1000.0f);
    CHECK(ltr.count == 1 && run_is(&ltr.runs[0], "abc 123"));
}

static void test_rtl_wrap_keeps_logical_line_breaks(void) {
    // Each line holds one word; the first word stays on the first line.
    RichLayout l = layout_of(HE_SHALOM " " HE_OLAM, 45.0f);
    CHECK(l.line_count == 2);
    const RichRun *runs[8];
    size_t n = drawn_runs(&l, runs, 8);
    CHECK(n == 2);
    CHECK(run_is(runs[0], HE_SHALOM) && runs[0]->y == 0.0f);
    CHECK(run_is(runs[1], HE_OLAM) && runs[1]->y == 20.0f);
}

static void test_shortcodes(void) {
    RichLayout l = layout_of("hi :smile: :party_parrot: :nope: 10:30:45", 1000.0f);
    int32_t smile = emoji_find(str_from_cstr("smile"));
    CHECK(smile >= 0);
    const RichRun *runs[16];
    size_t n = drawn_runs(&l, runs, 16);
    CHECK(n == 4);
    CHECK(runs[1]->kind == RICH_RUN_EMOJI);
    CHECK(run_is(runs[1], emoji_at((size_t)smile)->utf8));
    CHECK(runs[1]->src_len == strlen(":smile:"));
    CHECK(runs[2]->kind == RICH_RUN_EMOTE && runs[2]->emote_ref == 7);
    CHECK(run_is(runs[2], "party_parrot"));
    CHECK(run_is(runs[3], " :nope: 10:30:45"));  // Unknown names stay text.

    // The composer shows what was typed.
    RichStyle style = style_default();
    style.resolve_shortcodes = false;
    RichLayout raw = {0};
    arena_reset(&g_arena);
    CHECK(rich_text_layout(str_from_cstr(":smile:"), 1000.0f, &style, &g_arena, &raw) == ERR_OK);
    CHECK(raw.count == 1 && raw.runs[0].kind == RICH_RUN_TEXT);
}

static void test_jumbo(void) {
    RichLayout big = layout_of("\U0001F600 " FAMILY " :party_parrot:", 1000.0f);
    CHECK(big.is_jumbo);
    CHECK(big.height == 32.0f);
    CHECK(big.runs[0].glyph_h == 32.0f);
    RichLayout inline_l = layout_of("hi \U0001F600", 1000.0f);
    CHECK(!inline_l.is_jumbo);
    CHECK(inline_l.height == 20.0f);
    CHECK(inline_l.runs[inline_l.count - 1].glyph_h == 16.0f);
    // Too many emoji: inline size.
    char many[28 * 4 + 1] = {0};
    for (size_t i = 0; i < 28; i++) {
        memcpy(&many[i * 4], "\xF0\x9F\x98\x80", 4);
    }
    CHECK(!layout_of(many, 1000.0f).is_jumbo);
}

static void test_caret(void) {
    RichStyle style = style_default();
    style.resolve_shortcodes = false;
    const char *text = "ab \U0001F600c";
    RichLayout l = {0};
    arena_reset(&g_arena);
    CHECK(rich_text_layout(str_from_cstr(text), RICH_NO_WRAP, &style, &g_arena, &l) == ERR_OK);
    StrSlice s = str_from_cstr(text);
    CHECK(rich_text_caret_x(&l, s, 0, &style) == 0.0f);
    CHECK(rich_text_caret_x(&l, s, 1, &style) == 10.0f);
    CHECK(rich_text_caret_x(&l, s, 3, &style) == 30.0f);
    CHECK(rich_text_caret_x(&l, s, 7, &style) == 30.0f + 18.0f);  // After the emoji.
    CHECK(rich_text_caret_x(&l, s, s.len, &style) == 58.0f);
}

static size_t offset_at(const RichLayout *l, const char *text, float x, float y) {
    RichStyle style = style_default();
    return rich_text_offset_at(l, str_from_cstr(text), x, y, &style);
}

static void test_offset_at(void) {
    const char *text = "hello world foo";
    RichLayout l = layout_of(text, 120.0f);  // Line 1 "hello world ", line 2 "foo".
    CHECK(offset_at(&l, text, 24.0f, 5.0f) == 2);    // Nearest boundary wins.
    CHECK(offset_at(&l, text, 26.0f, 5.0f) == 3);
    CHECK(offset_at(&l, text, -50.0f, 5.0f) == 0);   // Left of a line: its start.
    CHECK(offset_at(&l, text, 14.0f, 25.0f) == 13);  // Second line.
    CHECK(offset_at(&l, text, 500.0f, 25.0f) == 15); // Right of a line: its end.
    CHECK(offset_at(&l, text, 50.0f, -10.0f) == 0);  // Above: start of text.
    CHECK(offset_at(&l, text, 50.0f, 300.0f) == 15); // Below: end of text.
}

static void test_offset_at_rtl_and_emoji(void) {
    const char *rtl = HE_SHALOM " " HE_OLAM;
    RichLayout l = layout_of(rtl, 200.0f);  // OLAM drawn at x 110..150.
    size_t olam = strlen(HE_SHALOM " ");
    CHECK(offset_at(&l, rtl, 148.0f, 5.0f) == olam);  // Right edge = logical start.
    CHECK(offset_at(&l, rtl, 112.0f, 5.0f) == strlen(rtl));
    CHECK(offset_at(&l, rtl, 141.0f, 5.0f) == olam + 2u);  // One letter in.

    const char *emoji = "a" FAMILY "b";
    RichLayout e = layout_of(emoji, 500.0f);
    size_t after = 1u + strlen(FAMILY);
    // The cluster is one unit: a hit inside it lands on either edge.
    size_t hit = offset_at(&e, emoji, 12.0f, 5.0f);
    CHECK(hit == 1u);
    hit = offset_at(&e, emoji, 25.0f, 5.0f);
    CHECK(hit == after);
}

static bool span(const RichRun *run, const char *text, size_t a, size_t b, float *x0, float *x1) {
    RichStyle style = style_default();
    return rich_text_run_span(run, str_from_cstr(text), a, b, &style, x0, x1);
}

static void test_run_span(void) {
    const char *text = "hello world foo";
    RichLayout l = layout_of(text, 120.0f);
    float x0 = 0.0f;
    float x1 = 0.0f;
    CHECK(span(&l.runs[0], text, 2, 8, &x0, &x1) && x0 == 20.0f && x1 == 80.0f);
    CHECK(!span(&l.runs[1], text, 2, 8, &x0, &x1));  // "foo" is outside.
    CHECK(span(&l.runs[1], text, 0, 15, &x0, &x1) && x0 == 0.0f && x1 == 30.0f);

    const char *rtl = HE_SHALOM " " HE_OLAM;
    RichLayout r = layout_of(rtl, 200.0f);
    size_t olam = strlen(HE_SHALOM " ");
    const RichRun *runs[8];
    CHECK(drawn_runs(&r, runs, 8) == 2);
    // The first logical letter of an RTL word sits at its right edge.
    CHECK(span(runs[0], rtl, olam, olam + 2u, &x0, &x1) && x0 == 140.0f && x1 == 150.0f);
}

static void test_bad_args_and_empty(void) {
    RichStyle style = style_default();
    RichLayout l = {0};
    CHECK(rich_text_layout(str_from_cstr("x"), 0.0f, &style, &g_arena, &l) == ERR_INVALID_ARG);
    CHECK(rich_text_layout(str_from_cstr("x"), 10.0f, NULL, &g_arena, &l) == ERR_INVALID_ARG);
    RichLayout empty = layout_of("", 100.0f);
    CHECK(empty.count == 0 && empty.line_count == 1);
}

static void test_uax9_character_level_bidi(void) {
    // 1. RTL letters immediately adjacent to European digits (no space):
    //    must split into RTL Hebrew + LTR digits, ordered [123][SHALOM] visually.
    RichLayout adj = layout_of(HE_SHALOM "123", 200.0f);
    const RichRun *runs[8];
    size_t n = drawn_runs(&adj, runs, 8);
    CHECK(n == 2);
    CHECK(run_is(runs[0], "123") && !runs[0]->is_rtl);
    CHECK(run_is(runs[1], HE_SHALOM) && runs[1]->is_rtl);
    CHECK(runs[1]->x + runs[1]->w == 200.0f);

    // 2. LTR word with embedded RTL inside parentheses: "foo(SHALOM)".
    RichLayout emb = layout_of("foo(" HE_SHALOM ")", 500.0f);
    n = drawn_runs(&emb, runs, 8);
    CHECK(n == 3);
    CHECK(run_is(runs[0], "foo(") && !runs[0]->is_rtl);
    CHECK(run_is(runs[1], HE_SHALOM) && runs[1]->is_rtl);
    CHECK(run_is(runs[2], ")") && !runs[2]->is_rtl);

    // 3. Paired brackets in RTL paragraph (UAX #9 N0 + L4 mirroring):
    //    "(" + HE_SHALOM + ")" resolves to RTL and mirrors '(' <-> ')'.
    RichLayout br = layout_of("(" HE_SHALOM ")", 200.0f);
    n = drawn_runs(&br, runs, 8);
    CHECK(n == 1 && br.runs[0].is_rtl);
    // Display string has mirrored brackets while logical source bytes stay intact.
    CHECK(run_is(runs[0], ")" HE_SHALOM "("));
    CHECK(runs[0]->src_start == 0 && runs[0]->src_len == strlen("(" HE_SHALOM ")"));

    // 4. UAX #9 W4/W5: currency terminator and decimal/hyphen inside numbers in RTL.
    RichLayout price = layout_of(HE_SHALOM " $12.50 " HE_OLAM, 500.0f);
    n = drawn_runs(&price, runs, 8);
    CHECK(n == 3);
    CHECK(run_is(runs[0], HE_OLAM) && runs[0]->is_rtl);
    CHECK(run_is(runs[1], "$12.50") && !runs[1]->is_rtl);
    CHECK(run_is(runs[2], HE_SHALOM) && runs[2]->is_rtl);

    // 5. Arabic Letter (AL) + European digits (W2: EN -> AN, W3: AL -> R).
    const char *ar = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7";  // "مرحبا"
    RichLayout ar_num = layout_of("\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 42", 200.0f);
    n = drawn_runs(&ar_num, runs, 8);
    CHECK(n == 2);
    CHECK(run_is(runs[0], "42") && !runs[0]->is_rtl);
    CHECK(run_is(runs[1], ar) && runs[1]->is_rtl);
}

static RichLayout layout_md(const char *text, float width) {
    RichStyle style = style_default();
    style.parse_markdown = true;
    RichLayout out = {0};
    arena_reset(&g_arena);
    ErrCode err = rich_text_layout(str_from_cstr(text), width, &style, &g_arena, &out);
    CHECK(err == ERR_OK);
    return out;
}

static void test_markdown_inline_and_blocks(void) {
    // Bold, italic, strikethrough, inline code.
    RichLayout l = layout_md("**bold** *ital* ***both*** ~~del~~ `code`", 600.0f);
    bool saw_bold = false, saw_ital = false, saw_both = false, saw_strike = false, saw_code = false;
    for (size_t i = 0; i < l.count; i++) {
        const RichRun *r = &l.runs[i];
        if (str_equals(r->text, str_from_cstr("bold")) && (r->style_flags & RICH_STYLE_BOLD) != 0) {
            saw_bold = true;
        }
        if (str_equals(r->text, str_from_cstr("ital")) && (r->style_flags & RICH_STYLE_ITALIC) != 0) {
            saw_ital = true;
        }
        if (str_equals(r->text, str_from_cstr("both")) &&
            (r->style_flags & (RICH_STYLE_BOLD | RICH_STYLE_ITALIC)) == (RICH_STYLE_BOLD | RICH_STYLE_ITALIC)) {
            saw_both = true;
        }
        if (str_equals(r->text, str_from_cstr("del")) && (r->style_flags & RICH_STYLE_STRIKE) != 0) {
            saw_strike = true;
        }
        if (str_equals(r->text, str_from_cstr("code")) && (r->style_flags & RICH_STYLE_INLINE_CODE) != 0) {
            saw_code = true;
        }
    }
    CHECK(saw_bold && saw_ital && saw_both && saw_strike && saw_code);

    // Blockquote and list items.
    RichLayout q = layout_md("> quoted line\n- bullet\n1. ordered", 500.0f);
    bool saw_quote_blk = false, saw_quote_run = false, saw_list_run = false;
    for (size_t i = 0; i < q.block_count; i++) {
        if (q.blocks[i].is_quote) {
            saw_quote_blk = true;
        }
    }
    for (size_t i = 0; i < q.count; i++) {
        if ((q.runs[i].style_flags & RICH_STYLE_QUOTE) != 0) { saw_quote_run = true; }
        if ((q.runs[i].style_flags & RICH_STYLE_LIST_ITEM) != 0) { saw_list_run = true; }
    }
    CHECK(saw_quote_blk && saw_quote_run && saw_list_run);

    // Fenced code block with syntax tokens + Copy button hit box.
    const char *src = "```c\nint main(void) { return 0; }\n```";
    RichLayout cb = layout_md(src, 500.0f);
    CHECK(cb.block_count == 1u && !cb.blocks[0].is_quote);
    CHECK(str_equals(cb.blocks[0].lang_label, str_from_cstr("c")));
    const RichBlock *hit = rich_text_code_copy_at(&cb, cb.blocks[0].copy_x + 2.0f, cb.blocks[0].copy_y + 2.0f);
    CHECK(hit == &cb.blocks[0]);
    CHECK(hit->code_len > 0 && (size_t)hit->code_start + hit->code_len <= strlen(src));
    bool saw_code_tok = false;
    for (size_t i = 0; i < cb.count; i++) {
        if (cb.runs[i].kind == RICH_RUN_CODE_TOKEN) {
            saw_code_tok = true;
            break;
        }
    }
    CHECK(saw_code_tok);
}

static void test_markdown_links_and_url_safety(void) {
    RichLayout l = layout_md("Visit https://example.com/docs and [Clack](https://clack.dev)!", 800.0f);
    size_t link_count = 0;
    const RichRun *first_link = NULL;
    for (size_t i = 0; i < l.count; i++) {
        if (l.runs[i].kind == RICH_RUN_LINK) {
            if (first_link == NULL) {
                first_link = &l.runs[i];
            }
            link_count++;
        }
    }
    CHECK(link_count == 2u && first_link != NULL);
    CHECK(str_equals(first_link->link_url, str_from_cstr("https://example.com/docs")));
    const RichRun *hit = rich_text_link_at(&l, first_link->x + 5.0f, first_link->y + 5.0f);
    CHECK(hit == first_link);

    // Unsafe schemes must NOT become clickable links.
    RichLayout bad = layout_md("[click](javascript:alert(1)) [file](file:///etc/passwd)", 800.0f);
    for (size_t i = 0; i < bad.count; i++) {
        CHECK(bad.runs[i].kind != RICH_RUN_LINK);
    }
    CHECK(rich_url_is_safe_scheme(str_from_cstr("https://example.com")));
    CHECK(rich_url_is_safe_scheme(str_from_cstr("http://example.com")));
    CHECK(!rich_url_is_safe_scheme(str_from_cstr("javascript:alert(1)")));
    CHECK(!rich_url_is_safe_scheme(str_from_cstr("file:///etc/hosts")));
    CHECK(rich_url_is_idn_or_punycode(str_from_cstr("https://xn--pple-43d.com/login")));
    CHECK(!rich_url_is_idn_or_punycode(str_from_cstr("https://example.com/path")));

    StrSlice found = {0};
    CHECK(rich_text_first_url(str_from_cstr("check https://clack.dev/v11 now"), &found));
    CHECK(str_equals(found, str_from_cstr("https://clack.dev/v11")));

    // Multi-line caret positioning.
    RichStyle st = style_default();
    RichLayout ml = layout_of("abc\ndef", 500.0f);
    float cx = 0.0f, cy = 0.0f;
    rich_text_caret_pos(&ml, str_from_cstr("abc\ndef"), 5u, &st, &cx, &cy);
    CHECK(cy == 20.0f && cx == 10.0f);  // Line 2, after 'd'.
}

int main(void) {
    if (arena_init(&g_arena, 1u << 20) != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_plain_wrap_and_merge);
    RUN_TEST(test_newlines_and_empty_lines);
    RUN_TEST(test_zwj_emoji_never_split);
    RUN_TEST(test_long_word_breaks_on_graphemes);
    RUN_TEST(test_rtl_paragraph_order_and_alignment);
    RUN_TEST(test_mixed_ltr_paragraph);
    RUN_TEST(test_numbers_in_rtl);
    RUN_TEST(test_rtl_wrap_keeps_logical_line_breaks);
    RUN_TEST(test_shortcodes);
    RUN_TEST(test_jumbo);
    RUN_TEST(test_caret);
    RUN_TEST(test_offset_at);
    RUN_TEST(test_offset_at_rtl_and_emoji);
    RUN_TEST(test_run_span);
    RUN_TEST(test_bad_args_and_empty);
    RUN_TEST(test_uax9_character_level_bidi);
    RUN_TEST(test_markdown_inline_and_blocks);
    RUN_TEST(test_markdown_links_and_url_safety);
    arena_destroy(&g_arena);
    return test_finish("rich_text");
}
