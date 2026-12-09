// Unit tests for the Part 12 zero-malloc single-pass VS Code syntax highlighter.

#include <string.h>

#include "test_util.h"
#include "ui/syntax_hl.h"
#include "ui/theme.h"

static void check_full_coverage(SyntaxLang lang, const char *code) {
    StrSlice src = str_from_cstr(code);
    SyntaxToken toks[256];
    size_t n = syntax_hl_tokenize(lang, src, toks, 256u);
    CHECK(n > 0u);
    size_t pos = 0;
    for (size_t i = 0; i < n; i++) {
        CHECK(toks[i].start == pos);
        CHECK(toks[i].len > 0u);
        CHECK(toks[i].start + toks[i].len <= src.len);
        pos += toks[i].len;
    }
    CHECK(pos == src.len);
}

static bool has_token(SyntaxLang lang, const char *code, const char *needle, SyntaxTokenKind kind) {
    StrSlice src = str_from_cstr(code);
    SyntaxToken toks[256];
    size_t n = syntax_hl_tokenize(lang, src, toks, 256u);
    StrSlice want = str_from_cstr(needle);
    for (size_t i = 0; i < n; i++) {
        if (toks[i].kind == kind &&
            str_equals(str_make(&src.ptr[toks[i].start], toks[i].len), want)) {
            return true;
        }
    }
    return false;
}

static void test_language_lookup(void) {
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("c")) == SYNTAX_LANG_C);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("C")) == SYNTAX_LANG_C);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("js")) == SYNTAX_LANG_JS);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("typescript")) == SYNTAX_LANG_TS);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("python")) == SYNTAX_LANG_PY);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("rust")) == SYNTAX_LANG_RS);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("golang")) == SYNTAX_LANG_GO);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("bash")) == SYNTAX_LANG_SH);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("json")) == SYNTAX_LANG_JSON);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("sql")) == SYNTAX_LANG_SQL);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("diff")) == SYNTAX_LANG_DIFF);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("html")) == SYNTAX_LANG_HTML);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("css")) == SYNTAX_LANG_CSS);
    CHECK(syntax_hl_lang_from_tag(str_from_cstr("unknown")) == SYNTAX_LANG_PLAIN);
}

static void test_all_languages(void) {
    const char *c_src = "static uint32_t add(int a) { return a + 42; } // note";
    check_full_coverage(SYNTAX_LANG_C, c_src);
    CHECK(has_token(SYNTAX_LANG_C, c_src, "static", SYNTAX_TOK_KEYWORD));
    CHECK(has_token(SYNTAX_LANG_C, c_src, "uint32_t", SYNTAX_TOK_TYPE));
    CHECK(has_token(SYNTAX_LANG_C, c_src, "add", SYNTAX_TOK_FUNCTION));
    CHECK(has_token(SYNTAX_LANG_C, c_src, "42", SYNTAX_TOK_NUMBER));
    CHECK(has_token(SYNTAX_LANG_C, c_src, "// note", SYNTAX_TOK_COMMENT));

    const char *py_src = "def greet(name):\n    return \"hi\" # comment";
    check_full_coverage(SYNTAX_LANG_PY, py_src);
    CHECK(has_token(SYNTAX_LANG_PY, py_src, "def", SYNTAX_TOK_KEYWORD));
    CHECK(has_token(SYNTAX_LANG_PY, py_src, "greet", SYNTAX_TOK_FUNCTION));
    CHECK(has_token(SYNTAX_LANG_PY, py_src, "\"hi\"", SYNTAX_TOK_STRING));
    CHECK(has_token(SYNTAX_LANG_PY, py_src, "# comment", SYNTAX_TOK_COMMENT));

    const char *js_src = "const fn = async (x) => x * 2;";
    check_full_coverage(SYNTAX_LANG_JS, js_src);
    CHECK(has_token(SYNTAX_LANG_JS, js_src, "const", SYNTAX_TOK_KEYWORD));
    CHECK(has_token(SYNTAX_LANG_JS, js_src, "async", SYNTAX_TOK_KEYWORD));

    const char *rs_src = "pub fn main() -> Result<u32, String> { Ok(1) }";
    check_full_coverage(SYNTAX_LANG_RS, rs_src);
    CHECK(has_token(SYNTAX_LANG_RS, rs_src, "pub", SYNTAX_TOK_KEYWORD));
    CHECK(has_token(SYNTAX_LANG_RS, rs_src, "Result", SYNTAX_TOK_TYPE));

    const char *go_src = "func run(x int) string { return \"ok\" }";
    check_full_coverage(SYNTAX_LANG_GO, go_src);
    CHECK(has_token(SYNTAX_LANG_GO, go_src, "func", SYNTAX_TOK_KEYWORD));

    const char *sh_src = "if [ -f a ]; then echo \"ok\"; fi";
    check_full_coverage(SYNTAX_LANG_SH, sh_src);
    CHECK(has_token(SYNTAX_LANG_SH, sh_src, "then", SYNTAX_TOK_KEYWORD));

    const char *json_src = "{\"key\": true, \"n\": 123}";
    check_full_coverage(SYNTAX_LANG_JSON, json_src);
    CHECK(has_token(SYNTAX_LANG_JSON, json_src, "\"key\"", SYNTAX_TOK_VARIABLE));
    CHECK(has_token(SYNTAX_LANG_JSON, json_src, "true", SYNTAX_TOK_KEYWORD));
    CHECK(has_token(SYNTAX_LANG_JSON, json_src, "123", SYNTAX_TOK_NUMBER));

    const char *sql_src = "SELECT id FROM messages WHERE id = 7 -- check";
    check_full_coverage(SYNTAX_LANG_SQL, sql_src);
    CHECK(has_token(SYNTAX_LANG_SQL, sql_src, "SELECT", SYNTAX_TOK_KEYWORD));
    CHECK(has_token(SYNTAX_LANG_SQL, sql_src, "-- check", SYNTAX_TOK_COMMENT));

    const char *diff_src = "@@ -1,2 +1,2 @@\n-old\n+new\n ctx";
    check_full_coverage(SYNTAX_LANG_DIFF, diff_src);
    CHECK(has_token(SYNTAX_LANG_DIFF, diff_src, "+new\n", SYNTAX_TOK_DIFF_ADD));
    CHECK(has_token(SYNTAX_LANG_DIFF, diff_src, "-old\n", SYNTAX_TOK_DIFF_DEL));

    const char *html_src = "<div class=\"box\">hello</div>";
    check_full_coverage(SYNTAX_LANG_HTML, html_src);
    CHECK(has_token(SYNTAX_LANG_HTML, html_src, "div", SYNTAX_TOK_KEYWORD));

    const char *css_src = ".btn { color: #ff00aa; padding: 8px; }";
    check_full_coverage(SYNTAX_LANG_CSS, css_src);
    CHECK(has_token(SYNTAX_LANG_CSS, css_src, "#ff00aa", SYNTAX_TOK_NUMBER));
}

static void test_theme_color_mapping(void) {
    ui_theme_select_preset(str_from_cstr("dracula"));
    const UiTheme *t = ui_theme_active();
    Clay_Color kw = syntax_hl_color(SYNTAX_TOK_KEYWORD, t);
    CHECK(kw.r == t->syntax.keyword.r && kw.g == t->syntax.keyword.g && kw.b == t->syntax.keyword.b);
    Clay_Color str_c = syntax_hl_color(SYNTAX_TOK_STRING, t);
    CHECK(str_c.r == t->syntax.string.r && str_c.g == t->syntax.string.g);
    Clay_Color com_c = syntax_hl_color(SYNTAX_TOK_COMMENT, t);
    CHECK(com_c.r == t->syntax.comment.r && com_c.g == t->syntax.comment.g);
}

int main(void) {
    RUN_TEST(test_language_lookup);
    RUN_TEST(test_all_languages);
    RUN_TEST(test_theme_color_mapping);
    return test_finish("syntax_hl");
}
