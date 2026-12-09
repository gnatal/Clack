#ifndef CLACK_UI_SYNTAX_HL_H
#define CLACK_UI_SYNTAX_HL_H

#include <stddef.h>
#include <stdint.h>

#include "core/str.h"
#include "ui/theme.h"

// Fast, zero-malloc single-pass syntax highlighter for fenced code blocks
// (Part 12). Colors map directly to the active VS Code theme's `UiSyntaxColors`
// (Part 11), so switching VS Code themes recolors all code blocks immediately.

typedef enum {
    SYNTAX_LANG_PLAIN = 0,
    SYNTAX_LANG_C,
    SYNTAX_LANG_JS,
    SYNTAX_LANG_TS,
    SYNTAX_LANG_PY,
    SYNTAX_LANG_RS,
    SYNTAX_LANG_GO,
    SYNTAX_LANG_SH,
    SYNTAX_LANG_JSON,
    SYNTAX_LANG_SQL,
    SYNTAX_LANG_DIFF,
    SYNTAX_LANG_HTML,
    SYNTAX_LANG_CSS,
} SyntaxLang;

typedef enum {
    SYNTAX_TOK_PLAIN = 0,
    SYNTAX_TOK_KEYWORD,
    SYNTAX_TOK_STRING,
    SYNTAX_TOK_COMMENT,
    SYNTAX_TOK_NUMBER,
    SYNTAX_TOK_FUNCTION,
    SYNTAX_TOK_TYPE,
    SYNTAX_TOK_OPERATOR,
    SYNTAX_TOK_VARIABLE,
    SYNTAX_TOK_DIFF_ADD,
    SYNTAX_TOK_DIFF_DEL,
} SyntaxTokenKind;

typedef struct {
    uint32_t start;  // Byte offset into `code`.
    uint32_t len;    // Byte length (> 0).
    SyntaxTokenKind kind;
} SyntaxToken;

// Maps a fenced code block language tag (case-insensitive, e.g. "c", "js",
// "ts", "py", "rs", "go", "sh", "json", "sql", "diff", "html", "css").
SyntaxLang syntax_hl_lang_from_tag(StrSlice tag);

// Human-readable canonical label for display in code block headers.
const char *syntax_hl_lang_name(SyntaxLang lang);

// Single-pass tokenizer over `code` (zero heap allocations).
// Emits contiguous, non-overlapping tokens covering `code` (stopping at `cap`
// tokens if `code` has more). Returns number of tokens written.
size_t syntax_hl_tokenize(SyntaxLang lang, StrSlice code, SyntaxToken *out, size_t cap);

// Maps a token kind to its color in `theme->syntax` (or `theme->text` for PLAIN).
Clay_Color syntax_hl_color(SyntaxTokenKind kind, const UiTheme *theme);

#endif
