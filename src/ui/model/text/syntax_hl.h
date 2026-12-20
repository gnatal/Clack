#ifndef CLACK_UI_SYNTAX_HL_H
#define CLACK_UI_SYNTAX_HL_H

#include <stddef.h>
#include <stdint.h>

#include "core/str.h"
#include "ui/theme/theme.h"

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
    uint32_t start;
    uint32_t len;
    SyntaxTokenKind kind;
} SyntaxToken;

SyntaxLang syntax_hl_lang_from_tag(StrSlice tag);

const char *syntax_hl_lang_name(SyntaxLang lang);

size_t syntax_hl_tokenize(SyntaxLang lang, StrSlice code, SyntaxToken *out, size_t cap);

Clay_Color syntax_hl_color(SyntaxTokenKind kind, const UiTheme *theme);

#endif
