#include "ui/syntax_hl.h"

#include <stdbool.h>
#include <string.h>

// ===========================================================================
// Helpers (ASCII classification, case-insensitive comparison)
// ===========================================================================

static char hl_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool hl_ieq_cstr(StrSlice s, const char *lit) {
    size_t n = strlen(lit);
    if (s.len != n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (hl_lower(s.ptr[i]) != hl_lower(lit[i])) {
            return false;
        }
    }
    return true;
}

static bool hl_eq_cstr(StrSlice s, const char *lit) {
    size_t n = strlen(lit);
    return s.len == n && (n == 0 || memcmp(s.ptr, lit, n) == 0);
}

static bool hl_is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool hl_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool hl_is_hexdigit(char c) {
    return hl_is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool hl_is_alnum(char c) {
    return hl_is_alpha(c) || hl_is_digit(c);
}

static bool hl_in_list(StrSlice word, const char *const *list, bool ignore_case) {
    for (size_t i = 0; list[i] != NULL; i++) {
        if (ignore_case ? hl_ieq_cstr(word, list[i]) : hl_eq_cstr(word, list[i])) {
            return true;
        }
    }
    return false;
}

static bool hl_push(SyntaxToken *out, size_t cap, size_t *count, size_t start, size_t len,
                    SyntaxTokenKind kind) {
    if (len == 0) {
        return true;
    }
    if (*count > 0 && out[*count - 1u].kind == kind &&
        (size_t)out[*count - 1u].start + out[*count - 1u].len == start) {
        out[*count - 1u].len += (uint32_t)len;
        return true;
    }
    if (*count >= cap) {
        return false;
    }
    out[*count] = (SyntaxToken){
        .start = (uint32_t)start,
        .len = (uint32_t)len,
        .kind = kind,
    };
    (*count)++;
    return true;
}

// ===========================================================================
// Language identification & color mapping
// ===========================================================================

SyntaxLang syntax_hl_lang_from_tag(StrSlice tag) {
    if (tag.len == 0) {
        return SYNTAX_LANG_PLAIN;
    }
    if (hl_ieq_cstr(tag, "c") || hl_ieq_cstr(tag, "h") || hl_ieq_cstr(tag, "cpp") ||
        hl_ieq_cstr(tag, "c++") || hl_ieq_cstr(tag, "cc")) {
        return SYNTAX_LANG_C;
    }
    if (hl_ieq_cstr(tag, "js") || hl_ieq_cstr(tag, "javascript") || hl_ieq_cstr(tag, "jsx") ||
        hl_ieq_cstr(tag, "mjs")) {
        return SYNTAX_LANG_JS;
    }
    if (hl_ieq_cstr(tag, "ts") || hl_ieq_cstr(tag, "typescript") || hl_ieq_cstr(tag, "tsx")) {
        return SYNTAX_LANG_TS;
    }
    if (hl_ieq_cstr(tag, "py") || hl_ieq_cstr(tag, "python") || hl_ieq_cstr(tag, "py3")) {
        return SYNTAX_LANG_PY;
    }
    if (hl_ieq_cstr(tag, "rs") || hl_ieq_cstr(tag, "rust")) {
        return SYNTAX_LANG_RS;
    }
    if (hl_ieq_cstr(tag, "go") || hl_ieq_cstr(tag, "golang")) {
        return SYNTAX_LANG_GO;
    }
    if (hl_ieq_cstr(tag, "sh") || hl_ieq_cstr(tag, "bash") || hl_ieq_cstr(tag, "zsh") ||
        hl_ieq_cstr(tag, "shell")) {
        return SYNTAX_LANG_SH;
    }
    if (hl_ieq_cstr(tag, "json") || hl_ieq_cstr(tag, "jsonc")) {
        return SYNTAX_LANG_JSON;
    }
    if (hl_ieq_cstr(tag, "sql") || hl_ieq_cstr(tag, "sqlite") || hl_ieq_cstr(tag, "postgres")) {
        return SYNTAX_LANG_SQL;
    }
    if (hl_ieq_cstr(tag, "diff") || hl_ieq_cstr(tag, "patch")) {
        return SYNTAX_LANG_DIFF;
    }
    if (hl_ieq_cstr(tag, "html") || hl_ieq_cstr(tag, "htm") || hl_ieq_cstr(tag, "xml")) {
        return SYNTAX_LANG_HTML;
    }
    if (hl_ieq_cstr(tag, "css") || hl_ieq_cstr(tag, "scss")) {
        return SYNTAX_LANG_CSS;
    }
    return SYNTAX_LANG_PLAIN;
}

const char *syntax_hl_lang_name(SyntaxLang lang) {
    switch (lang) {
    case SYNTAX_LANG_PLAIN: return "text";
    case SYNTAX_LANG_C:     return "c";
    case SYNTAX_LANG_JS:    return "js";
    case SYNTAX_LANG_TS:    return "ts";
    case SYNTAX_LANG_PY:    return "py";
    case SYNTAX_LANG_RS:    return "rs";
    case SYNTAX_LANG_GO:    return "go";
    case SYNTAX_LANG_SH:    return "sh";
    case SYNTAX_LANG_JSON:  return "json";
    case SYNTAX_LANG_SQL:   return "sql";
    case SYNTAX_LANG_DIFF:  return "diff";
    case SYNTAX_LANG_HTML:  return "html";
    case SYNTAX_LANG_CSS:   return "css";
    }
    return "text";
}

Clay_Color syntax_hl_color(SyntaxTokenKind kind, const UiTheme *theme) {
    if (theme == NULL) {
        theme = ui_theme_active();
    }
    switch (kind) {
    case SYNTAX_TOK_PLAIN:    return theme->text;
    case SYNTAX_TOK_KEYWORD:  return theme->syntax.keyword;
    case SYNTAX_TOK_STRING:   return theme->syntax.string;
    case SYNTAX_TOK_COMMENT:  return theme->syntax.comment;
    case SYNTAX_TOK_NUMBER:   return theme->syntax.number;
    case SYNTAX_TOK_FUNCTION: return theme->syntax.function;
    case SYNTAX_TOK_TYPE:     return theme->syntax.type;
    case SYNTAX_TOK_OPERATOR: return theme->syntax.operator_tok;
    case SYNTAX_TOK_VARIABLE: return theme->syntax.variable;
    case SYNTAX_TOK_DIFF_ADD: return theme->syntax.diff_add;
    case SYNTAX_TOK_DIFF_DEL: return theme->syntax.diff_del;
    }
    return theme->text;
}

// ===========================================================================
// Keyword / type tables
// ===========================================================================

static const char *const KW_C[] = {
    "auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern",
    "for", "goto", "if", "inline", "register", "restrict", "return", "sizeof", "static", "struct",
    "switch", "typedef", "union", "volatile", "while", "_Static_assert", "#include", "#define",
    "#ifdef", "#ifndef", "#endif", "#if", "#else", "#elif", "#pragma", "NULL", "true", "false", NULL,
};
static const char *const TY_C[] = {
    "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "bool",
    "size_t", "ssize_t", "ptrdiff_t", "int8_t", "int16_t", "int32_t", "int64_t",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "uintptr_t", NULL,
};

static const char *const KW_JS[] = {
    "async", "await", "break", "case", "catch", "class", "const", "continue", "debugger", "default",
    "delete", "do", "else", "export", "extends", "false", "finally", "for", "from", "function",
    "if", "import", "in", "instanceof", "let", "new", "null", "of", "return", "static", "super",
    "switch", "this", "throw", "true", "try", "typeof", "undefined", "var", "void", "while", "yield",
    "interface", "type", "enum", "implements", "readonly", "public", "private", "protected", "as", NULL,
};
static const char *const TY_JS[] = {
    "string", "number", "boolean", "any", "unknown", "never", "object", "symbol", "bigint",
    "Array", "Promise", "Map", "Set", "Record", "Partial", "Date", "Error", "RegExp", NULL,
};

static const char *const KW_PY[] = {
    "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del", "elif",
    "else", "except", "False", "finally", "for", "from", "global", "if", "import", "in", "is",
    "lambda", "None", "nonlocal", "not", "or", "pass", "raise", "return", "True", "try", "while",
    "with", "yield", "match", "case", NULL,
};
static const char *const TY_PY[] = {
    "int", "float", "str", "bool", "bytes", "list", "dict", "set", "tuple", "object",
    "Optional", "Union", "Any", "List", "Dict", "Tuple", "Set", "Sequence", NULL,
};

static const char *const KW_RS[] = {
    "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum", "extern",
    "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub",
    "ref", "return", "self", "Self", "static", "struct", "super", "trait", "true", "type", "unsafe",
    "use", "where", "while", NULL,
};
static const char *const TY_RS[] = {
    "bool", "char", "str", "i8", "i16", "i32", "i64", "i128", "isize",
    "u8", "u16", "u32", "u64", "u128", "usize", "f32", "f64",
    "String", "Vec", "Option", "Result", "Box", "Rc", "Arc", NULL,
};

static const char *const KW_GO[] = {
    "break", "case", "chan", "const", "continue", "default", "defer", "else", "fallthrough", "for",
    "func", "go", "goto", "if", "import", "interface", "map", "package", "range", "return", "select",
    "struct", "switch", "type", "var", "true", "false", "nil", "iota", NULL,
};
static const char *const TY_GO[] = {
    "bool", "byte", "complex64", "complex128", "error", "float32", "float64", "int", "int8",
    "int16", "int32", "int64", "rune", "string", "uint", "uint8", "uint16", "uint32", "uint64",
    "uintptr", "any", NULL,
};

static const char *const KW_SH[] = {
    "if", "then", "else", "elif", "fi", "for", "in", "do", "done", "while", "until", "case", "esac",
    "function", "select", "return", "exit", "export", "local", "readonly", "unset", "shift",
    "true", "false", "break", "continue", NULL,
};

static const char *const KW_SQL[] = {
    "SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET", "DELETE", "CREATE",
    "TABLE", "INDEX", "VIEW", "TRIGGER", "DROP", "ALTER", "ADD", "COLUMN", "JOIN", "LEFT", "RIGHT",
    "INNER", "OUTER", "ON", "AND", "OR", "NOT", "IN", "IS", "NULL", "AS", "ORDER", "BY", "GROUP",
    "HAVING", "LIMIT", "OFFSET", "ASC", "DESC", "DISTINCT", "UNION", "ALL", "CASE", "WHEN", "THEN",
    "ELSE", "END", "EXISTS", "PRIMARY", "KEY", "FOREIGN", "REFERENCES", "UNIQUE", "CHECK", "DEFAULT",
    "BEGIN", "COMMIT", "ROLLBACK", "PRAGMA", "CONFLICT", "MATCH", "VIRTUAL", "USING", NULL,
};
static const char *const TY_SQL[] = {
    "INTEGER", "INT", "BIGINT", "TEXT", "VARCHAR", "BLOB", "REAL", "FLOAT", "DOUBLE",
    "NUMERIC", "BOOLEAN", "DATE", "TIMESTAMP", NULL,
};

// ===========================================================================
// Specialized tokenizers (DIFF, JSON, HTML, CSS)
// ===========================================================================

static size_t hl_scan_line_end(StrSlice code, size_t pos) {
    while (pos < code.len && code.ptr[pos] != '\n') {
        pos++;
    }
    return pos;
}

static size_t hl_tokenize_diff(StrSlice code, SyntaxToken *out, size_t cap) {
    size_t count = 0;
    size_t pos = 0;
    while (pos < code.len) {
        size_t end = hl_scan_line_end(code, pos);
        SyntaxTokenKind kind = SYNTAX_TOK_PLAIN;
        if (end > pos) {
            char c = code.ptr[pos];
            if (c == '@' && pos + 1 < end && code.ptr[pos + 1] == '@') {
                kind = SYNTAX_TOK_KEYWORD;
            } else if (c == '+') {
                kind = (pos + 2 < end && code.ptr[pos + 1] == '+' && code.ptr[pos + 2] == '+')
                           ? SYNTAX_TOK_KEYWORD : SYNTAX_TOK_DIFF_ADD;
            } else if (c == '-') {
                kind = (pos + 2 < end && code.ptr[pos + 1] == '-' && code.ptr[pos + 2] == '-')
                           ? SYNTAX_TOK_KEYWORD : SYNTAX_TOK_DIFF_DEL;
            }
        }
        size_t next = (end < code.len) ? end + 1u : end;
        if (!hl_push(out, cap, &count, pos, next - pos, kind)) {
            break;
        }
        pos = next;
    }
    return count;
}

static size_t hl_scan_quoted(StrSlice code, size_t pos, char quote) {
    size_t i = pos + 1u;
    while (i < code.len) {
        if (code.ptr[i] == '\\' && i + 1u < code.len) {
            i += 2u;
            continue;
        }
        if (code.ptr[i] == quote) {
            return i + 1u;
        }
        if (code.ptr[i] == '\n' && quote != '`') {
            return i;
        }
        i++;
    }
    return i;
}

static size_t hl_scan_number(StrSlice code, size_t pos) {
    size_t i = pos;
    if (i + 1u < code.len && code.ptr[i] == '0' &&
        (code.ptr[i + 1u] == 'x' || code.ptr[i + 1u] == 'X')) {
        i += 2u;
        while (i < code.len && (hl_is_hexdigit(code.ptr[i]) || code.ptr[i] == '_')) {
            i++;
        }
        return i;
    }
    while (i < code.len && (hl_is_digit(code.ptr[i]) || code.ptr[i] == '_')) {
        i++;
    }
    if (i < code.len && code.ptr[i] == '.' && i + 1u < code.len && hl_is_digit(code.ptr[i + 1u])) {
        i++;
        while (i < code.len && (hl_is_digit(code.ptr[i]) || code.ptr[i] == '_')) {
            i++;
        }
    }
    if (i < code.len && (code.ptr[i] == 'e' || code.ptr[i] == 'E')) {
        size_t j = i + 1u;
        if (j < code.len && (code.ptr[j] == '+' || code.ptr[j] == '-')) {
            j++;
        }
        if (j < code.len && hl_is_digit(code.ptr[j])) {
            i = j;
            while (i < code.len && hl_is_digit(code.ptr[i])) {
                i++;
            }
        }
    }
    // Optional integer/float suffixes (u, ll, f, etc.)
    while (i < code.len && (code.ptr[i] == 'u' || code.ptr[i] == 'U' ||
                            code.ptr[i] == 'l' || code.ptr[i] == 'L' ||
                            code.ptr[i] == 'f' || code.ptr[i] == 'F')) {
        i++;
    }
    return i;
}

static size_t hl_tokenize_json(StrSlice code, SyntaxToken *out, size_t cap) {
    size_t count = 0;
    size_t pos = 0;
    while (pos < code.len) {
        char c = code.ptr[pos];
        if (c == '/' && pos + 1u < code.len && code.ptr[pos + 1u] == '/') {
            size_t end = hl_scan_line_end(code, pos);
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_COMMENT)) { break; }
            pos = end;
        } else if (c == '"') {
            size_t end = hl_scan_quoted(code, pos, '"');
            // Peek ahead for ':' to distinguish object keys from string values.
            size_t peek = end;
            while (peek < code.len && (code.ptr[peek] == ' ' || code.ptr[peek] == '\t')) {
                peek++;
            }
            SyntaxTokenKind kind = (peek < code.len && code.ptr[peek] == ':')
                                       ? SYNTAX_TOK_VARIABLE : SYNTAX_TOK_STRING;
            if (!hl_push(out, cap, &count, pos, end - pos, kind)) { break; }
            pos = end;
        } else if (hl_is_digit(c) || (c == '-' && pos + 1u < code.len && hl_is_digit(code.ptr[pos + 1u]))) {
            size_t start = pos;
            if (c == '-') { pos++; }
            size_t end = hl_scan_number(code, pos);
            if (!hl_push(out, cap, &count, start, end - start, SYNTAX_TOK_NUMBER)) { break; }
            pos = end;
        } else if (hl_is_alpha(c)) {
            size_t end = pos + 1u;
            while (end < code.len && hl_is_alnum(code.ptr[end])) { end++; }
            StrSlice w = str_make(code.ptr + pos, end - pos);
            SyntaxTokenKind kind = (hl_eq_cstr(w, "true") || hl_eq_cstr(w, "false") || hl_eq_cstr(w, "null"))
                                       ? SYNTAX_TOK_KEYWORD : SYNTAX_TOK_PLAIN;
            if (!hl_push(out, cap, &count, pos, end - pos, kind)) { break; }
            pos = end;
        } else if (c == '{' || c == '}' || c == '[' || c == ']' || c == ':' || c == ',') {
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_OPERATOR)) { break; }
            pos++;
        } else {
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_PLAIN)) { break; }
            pos++;
        }
    }
    return count;
}

static size_t hl_tokenize_html(StrSlice code, SyntaxToken *out, size_t cap) {
    size_t count = 0;
    size_t pos = 0;
    bool in_tag = false;
    while (pos < code.len) {
        if (!in_tag && pos + 3u < code.len && memcmp(code.ptr + pos, "<!--", 4u) == 0) {
            size_t end = pos + 4u;
            while (end + 2u < code.len && memcmp(code.ptr + end, "-->", 3u) != 0) { end++; }
            end = (end + 3u <= code.len && memcmp(code.ptr + end, "-->", 3u) == 0) ? end + 3u : code.len;
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_COMMENT)) { break; }
            pos = end;
        } else if (!in_tag && code.ptr[pos] == '<') {
            in_tag = true;
            size_t end = pos + 1u;
            if (end < code.len && (code.ptr[end] == '/' || code.ptr[end] == '!')) { end++; }
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_OPERATOR)) { break; }
            pos = end;
            size_t name_end = pos;
            while (name_end < code.len &&
                   (hl_is_alnum(code.ptr[name_end]) || code.ptr[name_end] == '-' || code.ptr[name_end] == ':')) {
                name_end++;
            }
            if (name_end > pos) {
                if (!hl_push(out, cap, &count, pos, name_end - pos, SYNTAX_TOK_KEYWORD)) { break; }
                pos = name_end;
            }
        } else if (in_tag && code.ptr[pos] == '>') {
            in_tag = false;
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_OPERATOR)) { break; }
            pos++;
        } else if (in_tag && (code.ptr[pos] == '"' || code.ptr[pos] == '\'')) {
            size_t end = hl_scan_quoted(code, pos, code.ptr[pos]);
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_STRING)) { break; }
            pos = end;
        } else if (in_tag && hl_is_alpha(code.ptr[pos])) {
            size_t end = pos + 1u;
            while (end < code.len && (hl_is_alnum(code.ptr[end]) || code.ptr[end] == '-')) { end++; }
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_VARIABLE)) { break; }
            pos = end;
        } else if (in_tag && (code.ptr[pos] == '=' || code.ptr[pos] == '/')) {
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_OPERATOR)) { break; }
            pos++;
        } else {
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_PLAIN)) { break; }
            pos++;
        }
    }
    return count;
}

static size_t hl_tokenize_css(StrSlice code, SyntaxToken *out, size_t cap) {
    size_t count = 0;
    size_t pos = 0;
    bool in_block = false;
    while (pos < code.len) {
        char c = code.ptr[pos];
        if (c == '/' && pos + 1u < code.len && code.ptr[pos + 1u] == '*') {
            size_t end = pos + 2u;
            while (end + 1u < code.len && !(code.ptr[end] == '*' && code.ptr[end + 1u] == '/')) { end++; }
            end = (end + 2u <= code.len && code.ptr[end] == '*' && code.ptr[end + 1u] == '/') ? end + 2u : code.len;
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_COMMENT)) { break; }
            pos = end;
        } else if (c == '"' || c == '\'') {
            size_t end = hl_scan_quoted(code, pos, c);
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_STRING)) { break; }
            pos = end;
        } else if (c == '{') {
            in_block = true;
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_OPERATOR)) { break; }
            pos++;
        } else if (c == '}') {
            in_block = false;
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_OPERATOR)) { break; }
            pos++;
        } else if (c == '#' && pos + 1u < code.len && hl_is_hexdigit(code.ptr[pos + 1u])) {
            size_t end = pos + 1u;
            while (end < code.len && hl_is_hexdigit(code.ptr[end])) { end++; }
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_NUMBER)) { break; }
            pos = end;
        } else if (hl_is_digit(c)) {
            size_t end = hl_scan_number(code, pos);
            while (end < code.len && (hl_is_alpha(code.ptr[end]) || code.ptr[end] == '%')) { end++; }
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_NUMBER)) { break; }
            pos = end;
        } else if (c == '@' || c == '.') {
            size_t end = pos + 1u;
            while (end < code.len && (hl_is_alnum(code.ptr[end]) || code.ptr[end] == '-')) { end++; }
            SyntaxTokenKind kind = (c == '@') ? SYNTAX_TOK_KEYWORD : SYNTAX_TOK_TYPE;
            if (!hl_push(out, cap, &count, pos, end - pos, kind)) { break; }
            pos = end;
        } else if (hl_is_alpha(c) || c == '-') {
            size_t end = pos + 1u;
            while (end < code.len && (hl_is_alnum(code.ptr[end]) || code.ptr[end] == '-')) { end++; }
            SyntaxTokenKind kind = in_block ? SYNTAX_TOK_VARIABLE : SYNTAX_TOK_KEYWORD;
            if (!hl_push(out, cap, &count, pos, end - pos, kind)) { break; }
            pos = end;
        } else if (c == ':' || c == ';' || c == ',' || c == '(' || c == ')') {
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_OPERATOR)) { break; }
            pos++;
        } else {
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_PLAIN)) { break; }
            pos++;
        }
    }
    return count;
}

// ===========================================================================
// General C-like / Python / Shell / SQL tokenizer
// ===========================================================================

static SyntaxTokenKind hl_classify_word(SyntaxLang lang, StrSlice word, bool next_is_paren) {
    const char *const *kws = NULL;
    const char *const *tys = NULL;
    bool ignore_case = (lang == SYNTAX_LANG_SQL);
    switch (lang) {
    case SYNTAX_LANG_C:   kws = KW_C;  tys = TY_C;  break;
    case SYNTAX_LANG_JS:
    case SYNTAX_LANG_TS:  kws = KW_JS; tys = TY_JS; break;
    case SYNTAX_LANG_PY:  kws = KW_PY; tys = TY_PY; break;
    case SYNTAX_LANG_RS:  kws = KW_RS; tys = TY_RS; break;
    case SYNTAX_LANG_GO:  kws = KW_GO; tys = TY_GO; break;
    case SYNTAX_LANG_SH:  kws = KW_SH; tys = NULL;  break;
    case SYNTAX_LANG_SQL: kws = KW_SQL; tys = TY_SQL; break;
    default: break;
    }
    if (kws != NULL && hl_in_list(word, kws, ignore_case)) {
        return SYNTAX_TOK_KEYWORD;
    }
    if (tys != NULL && hl_in_list(word, tys, ignore_case)) {
        return SYNTAX_TOK_TYPE;
    }
    if (next_is_paren) {
        return SYNTAX_TOK_FUNCTION;
    }
    // PascalCase identifiers are conventionally types in C/JS/TS/Rust/Go/Py.
    if (lang != SYNTAX_LANG_SH && lang != SYNTAX_LANG_SQL &&
        word.len >= 2u && word.ptr[0] >= 'A' && word.ptr[0] <= 'Z') {
        bool has_lower = false;
        for (size_t i = 1; i < word.len; i++) {
            if (word.ptr[i] >= 'a' && word.ptr[i] <= 'z') {
                has_lower = true;
                break;
            }
        }
        if (has_lower) {
            return SYNTAX_TOK_TYPE;
        }
    }
    return SYNTAX_TOK_PLAIN;
}

static bool hl_is_operator_char(char c) {
    return strchr("+-*/%=<>!&|^~?:;.,()[]{}", c) != NULL;
}

static size_t hl_tokenize_code(SyntaxLang lang, StrSlice code, SyntaxToken *out, size_t cap) {
    bool has_slash_comment = (lang == SYNTAX_LANG_C || lang == SYNTAX_LANG_JS ||
                              lang == SYNTAX_LANG_TS || lang == SYNTAX_LANG_RS ||
                              lang == SYNTAX_LANG_GO);
    bool has_hash_comment = (lang == SYNTAX_LANG_PY || lang == SYNTAX_LANG_SH);
    bool has_dash_comment = (lang == SYNTAX_LANG_SQL);
    bool has_backtick_str = (lang == SYNTAX_LANG_JS || lang == SYNTAX_LANG_TS ||
                             lang == SYNTAX_LANG_GO || lang == SYNTAX_LANG_SH);
    size_t count = 0;
    size_t pos = 0;
    while (pos < code.len) {
        char c = code.ptr[pos];
        // Line comments
        if ((has_slash_comment && c == '/' && pos + 1u < code.len && code.ptr[pos + 1u] == '/') ||
            (has_hash_comment && c == '#') ||
            (has_dash_comment && c == '-' && pos + 1u < code.len && code.ptr[pos + 1u] == '-')) {
            size_t end = hl_scan_line_end(code, pos);
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_COMMENT)) { break; }
            pos = end;
            continue;
        }
        // Block comments /* ... */
        if ((has_slash_comment || lang == SYNTAX_LANG_SQL) &&
            c == '/' && pos + 1u < code.len && code.ptr[pos + 1u] == '*') {
            size_t end = pos + 2u;
            while (end + 1u < code.len && !(code.ptr[end] == '*' && code.ptr[end + 1u] == '/')) {
                end++;
            }
            end = (end + 2u <= code.len && code.ptr[end] == '*' && code.ptr[end + 1u] == '/')
                      ? end + 2u : code.len;
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_COMMENT)) { break; }
            pos = end;
            continue;
        }
        // C preprocessor directives (#include, #define, ...)
        if (lang == SYNTAX_LANG_C && c == '#') {
            size_t end = pos + 1u;
            while (end < code.len && hl_is_alnum(code.ptr[end])) { end++; }
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_KEYWORD)) { break; }
            pos = end;
            continue;
        }
        // Shell variables ($VAR, ${VAR})
        if (lang == SYNTAX_LANG_SH && c == '$') {
            size_t end = pos + 1u;
            if (end < code.len && code.ptr[end] == '{') {
                while (end < code.len && code.ptr[end] != '}') { end++; }
                if (end < code.len) { end++; }
            } else {
                while (end < code.len && hl_is_alnum(code.ptr[end])) { end++; }
            }
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_VARIABLE)) { break; }
            pos = end;
            continue;
        }
        // Strings
        if (c == '"' || c == '\'' || (has_backtick_str && c == '`')) {
            size_t end = hl_scan_quoted(code, pos, c);
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_STRING)) { break; }
            pos = end;
            continue;
        }
        // Numbers
        if (hl_is_digit(c)) {
            size_t end = hl_scan_number(code, pos);
            if (!hl_push(out, cap, &count, pos, end - pos, SYNTAX_TOK_NUMBER)) { break; }
            pos = end;
            continue;
        }
        // Identifiers / keywords / types / functions
        if (hl_is_alpha(c)) {
            size_t end = pos + 1u;
            while (end < code.len && hl_is_alnum(code.ptr[end])) { end++; }
            bool next_is_paren = (end < code.len && code.ptr[end] == '(');
            SyntaxTokenKind kind = hl_classify_word(lang, str_make(code.ptr + pos, end - pos),
                                                    next_is_paren);
            if (!hl_push(out, cap, &count, pos, end - pos, kind)) { break; }
            pos = end;
            continue;
        }
        // Operators & punctuation
        if (hl_is_operator_char(c)) {
            if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_OPERATOR)) { break; }
            pos++;
            continue;
        }
        // Whitespace / UTF-8 / other
        if (!hl_push(out, cap, &count, pos, 1u, SYNTAX_TOK_PLAIN)) { break; }
        pos++;
    }
    return count;
}

size_t syntax_hl_tokenize(SyntaxLang lang, StrSlice code, SyntaxToken *out, size_t cap) {
    if (out == NULL || cap == 0 || code.ptr == NULL || code.len == 0) {
        return 0;
    }
    switch (lang) {
    case SYNTAX_LANG_PLAIN: {
        size_t count = 0;
        hl_push(out, cap, &count, 0u, code.len, SYNTAX_TOK_PLAIN);
        return count;
    }
    case SYNTAX_LANG_DIFF: return hl_tokenize_diff(code, out, cap);
    case SYNTAX_LANG_JSON: return hl_tokenize_json(code, out, cap);
    case SYNTAX_LANG_HTML: return hl_tokenize_html(code, out, cap);
    case SYNTAX_LANG_CSS:  return hl_tokenize_css(code, out, cap);
    case SYNTAX_LANG_C:
    case SYNTAX_LANG_JS:
    case SYNTAX_LANG_TS:
    case SYNTAX_LANG_PY:
    case SYNTAX_LANG_RS:
    case SYNTAX_LANG_GO:
    case SYNTAX_LANG_SH:
    case SYNTAX_LANG_SQL:
        return hl_tokenize_code(lang, code, out, cap);
    }
    return 0;
}
