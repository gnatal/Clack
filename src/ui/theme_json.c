#include "ui/theme_json.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/unicode.h"

// ===========================================================================
// Color utilities
// ===========================================================================

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static int hex_byte(char hi, char lo) {
    int a = hex_nibble(hi);
    int b = hex_nibble(lo);
    if (a < 0 || b < 0) {
        return -1;
    }
    return (a << 4) | b;
}

bool theme_json_parse_hex_color(StrSlice hex, Clay_Color *out_color) {
    if (hex.ptr == NULL || out_color == NULL || hex.len < 4 || hex.ptr[0] != '#') {
        return false;
    }
    int r = 0, g = 0, b = 0, a = 255;
    if (hex.len == 4 || hex.len == 5) {
        r = hex_nibble(hex.ptr[1]);
        g = hex_nibble(hex.ptr[2]);
        b = hex_nibble(hex.ptr[3]);
        if (r < 0 || g < 0 || b < 0) {
            return false;
        }
        r *= 17;
        g *= 17;
        b *= 17;
        if (hex.len == 5) {
            a = hex_nibble(hex.ptr[4]);
            if (a < 0) {
                return false;
            }
            a *= 17;
        }
    } else if (hex.len == 7 || hex.len == 9) {
        r = hex_byte(hex.ptr[1], hex.ptr[2]);
        g = hex_byte(hex.ptr[3], hex.ptr[4]);
        b = hex_byte(hex.ptr[5], hex.ptr[6]);
        if (r < 0 || g < 0 || b < 0) {
            return false;
        }
        if (hex.len == 9) {
            a = hex_byte(hex.ptr[7], hex.ptr[8]);
            if (a < 0) {
                return false;
            }
        }
    } else {
        return false;
    }
    *out_color = (Clay_Color){(float)r, (float)g, (float)b, (float)a};
    return true;
}

static float clamp_ch(float v) {
    if (v < 0.0f) {
        return 0.0f;
    }
    if (v > 255.0f) {
        return 255.0f;
    }
    return v;
}

static Clay_Color shift_color(Clay_Color c, float delta) {
    return (Clay_Color){
        clamp_ch(c.r + delta),
        clamp_ch(c.g + delta),
        clamp_ch(c.b + delta),
        c.a,
    };
}

static Clay_Color blend_color(Clay_Color a, Clay_Color b, float t) {
    return (Clay_Color){
        clamp_ch(a.r + (b.r - a.r) * t),
        clamp_ch(a.g + (b.g - a.g) * t),
        clamp_ch(a.b + (b.b - a.b) * t),
        255.0f,
    };
}

// ===========================================================================
// Safe ID sanitization
// ===========================================================================

ErrCode theme_json_sanitize_id(StrSlice raw, char out[UI_THEME_ID_MAX]) {
    if (out == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t n = 0;
    bool prev_dash = false;
    for (size_t i = 0; i < raw.len && n + 1 < UI_THEME_ID_MAX; i++) {
        char c = raw.ptr[i];
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        bool is_alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (is_alnum) {
            out[n++] = c;
            prev_dash = false;
        } else if ((c == '-' || c == ' ' || c == '.') && n > 0 && !prev_dash) {
            out[n++] = '-';
            prev_dash = true;
        }
    }
    while (n > 0 && out[n - 1] == '-') {
        n--;
    }
    if (n == 0) {
        snprintf(out, UI_THEME_ID_MAX, "custom-theme");
        return ERR_OK;
    }
    out[n] = '\0';
    return ERR_OK;
}

// ===========================================================================
// Bounded JSONC scanner
// ===========================================================================

typedef struct {
    const char *src;
    size_t len;
    size_t pos;
    uint32_t depth;
} JsonScanner;

static void json_skip_ws(JsonScanner *s) {
    while (s->pos < s->len) {
        char c = s->src[s->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            s->pos++;
            continue;
        }
        // Line comment: // ...
        if (c == '/' && s->pos + 1 < s->len && s->src[s->pos + 1] == '/') {
            s->pos += 2;
            while (s->pos < s->len && s->src[s->pos] != '\n') {
                s->pos++;
            }
            continue;
        }
        // Block comment: /* ... */
        if (c == '/' && s->pos + 1 < s->len && s->src[s->pos + 1] == '*') {
            s->pos += 2;
            while (s->pos + 1 < s->len && !(s->src[s->pos] == '*' && s->src[s->pos + 1] == '/')) {
                s->pos++;
            }
            s->pos = (s->pos + 1 < s->len) ? (s->pos + 2) : s->len;
            continue;
        }
        break;
    }
}

// Parses a JSON string into `out` (truncated cleanly at cap - 1 if longer,
// while still validating the rest of the string literal).
static bool json_parse_string(JsonScanner *s, char *out, size_t cap, size_t *out_len) {
    json_skip_ws(s);
    if (s->pos >= s->len || s->src[s->pos] != '"') {
        return false;
    }
    s->pos++;
    size_t written = 0;
    while (s->pos < s->len) {
        unsigned char c = (unsigned char)s->src[s->pos++];
        if (c == '"') {
            if (out != NULL && cap > 0) {
                out[written] = '\0';
            }
            if (out_len != NULL) {
                *out_len = written;
            }
            return true;
        }
        if (c < 0x20u) {
            return false;  // Unescaped control character.
        }
        if (c != '\\') {
            if (out != NULL && written + 1 < cap) {
                out[written++] = (char)c;
            }
            continue;
        }
        if (s->pos >= s->len) {
            return false;
        }
        char esc = s->src[s->pos++];
        char decoded = 0;
        switch (esc) {
        case '"':  decoded = '"'; break;
        case '\\': decoded = '\\'; break;
        case '/':  decoded = '/'; break;
        case 'b':  decoded = '\b'; break;
        case 'f':  decoded = '\f'; break;
        case 'n':  decoded = '\n'; break;
        case 'r':  decoded = '\r'; break;
        case 't':  decoded = '\t'; break;
        case 'u': {
            if (s->pos + 4 > s->len) {
                return false;
            }
            uint32_t cp = 0;
            for (int i = 0; i < 4; i++) {
                int nib = hex_nibble(s->src[s->pos + (size_t)i]);
                if (nib < 0) {
                    return false;
                }
                cp = (cp << 4) | (uint32_t)nib;
            }
            s->pos += 4;
            // Encode valid BMP scalar values (skip lone surrogates safely).
            if (cp < 0xD800u || cp > 0xDFFFu) {
                char u8[4];
                size_t u8_len = utf8_encode(cp, u8);
                if (out != NULL && written + u8_len < cap) {
                    memcpy(out + written, u8, u8_len);
                    written += u8_len;
                }
            }
            continue;
        }
        default:
            return false;
        }
        if (out != NULL && written + 1 < cap) {
            out[written++] = decoded;
        }
    }
    return false;
}

static bool json_skip_value(JsonScanner *s);

static bool json_skip_literal(JsonScanner *s, const char *lit) {
    size_t n = strlen(lit);
    if (s->pos + n > s->len || memcmp(s->src + s->pos, lit, n) != 0) {
        return false;
    }
    s->pos += n;
    return true;
}

static bool json_skip_number(JsonScanner *s) {
    size_t start = s->pos;
    if (s->pos < s->len && s->src[s->pos] == '-') {
        s->pos++;
    }
    if (s->pos >= s->len || s->src[s->pos] < '0' || s->src[s->pos] > '9') {
        return false;
    }
    while (s->pos < s->len && s->src[s->pos] >= '0' && s->src[s->pos] <= '9') {
        s->pos++;
    }
    if (s->pos < s->len && s->src[s->pos] == '.') {
        s->pos++;
        if (s->pos >= s->len || s->src[s->pos] < '0' || s->src[s->pos] > '9') {
            return false;
        }
        while (s->pos < s->len && s->src[s->pos] >= '0' && s->src[s->pos] <= '9') {
            s->pos++;
        }
    }
    if (s->pos < s->len && (s->src[s->pos] == 'e' || s->src[s->pos] == 'E')) {
        s->pos++;
        if (s->pos < s->len && (s->src[s->pos] == '+' || s->src[s->pos] == '-')) {
            s->pos++;
        }
        if (s->pos >= s->len || s->src[s->pos] < '0' || s->src[s->pos] > '9') {
            return false;
        }
        while (s->pos < s->len && s->src[s->pos] >= '0' && s->src[s->pos] <= '9') {
            s->pos++;
        }
    }
    return s->pos > start;
}

static bool json_skip_array(JsonScanner *s) {
    if (s->depth >= THEME_JSON_MAX_DEPTH) {
        return false;
    }
    s->pos++;  // '['
    s->depth++;
    bool ok = false;
    for (;;) {
        json_skip_ws(s);
        if (s->pos >= s->len) {
            break;
        }
        if (s->src[s->pos] == ']') {
            s->pos++;
            ok = true;
            break;
        }
        if (!json_skip_value(s)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos < s->len && s->src[s->pos] == ',') {
            s->pos++;
            continue;
        }
        if (s->pos < s->len && s->src[s->pos] == ']') {
            s->pos++;
            ok = true;
            break;
        }
        break;
    }
    s->depth--;
    return ok;
}

static bool json_skip_object(JsonScanner *s) {
    if (s->depth >= THEME_JSON_MAX_DEPTH) {
        return false;
    }
    s->pos++;  // '{'
    s->depth++;
    bool ok = false;
    for (;;) {
        json_skip_ws(s);
        if (s->pos >= s->len) {
            break;
        }
        if (s->src[s->pos] == '}') {
            s->pos++;
            ok = true;
            break;
        }
        if (!json_parse_string(s, NULL, 0, NULL)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos >= s->len || s->src[s->pos] != ':') {
            break;
        }
        s->pos++;
        if (!json_skip_value(s)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos < s->len && s->src[s->pos] == ',') {
            s->pos++;
            continue;
        }
        if (s->pos < s->len && s->src[s->pos] == '}') {
            s->pos++;
            ok = true;
            break;
        }
        break;
    }
    s->depth--;
    return ok;
}

static bool json_skip_value(JsonScanner *s) {
    json_skip_ws(s);
    if (s->pos >= s->len) {
        return false;
    }
    switch (s->src[s->pos]) {
    case '{': return json_skip_object(s);
    case '[': return json_skip_array(s);
    case '"': return json_parse_string(s, NULL, 0, NULL);
    case 't': return json_skip_literal(s, "true");
    case 'f': return json_skip_literal(s, "false");
    case 'n': return json_skip_literal(s, "null");
    default:  return json_skip_number(s);
    }
}

// ===========================================================================
// VS Code color & tokenColors mapping
// ===========================================================================

enum {
    SET_BG               = 1ull << 0,
    SET_PANEL            = 1ull << 1,
    SET_SIDEBAR          = 1ull << 2,
    SET_ACTIVITY_BAR     = 1ull << 3,
    SET_INPUT_BG         = 1ull << 4,
    SET_ROW_HOVER        = 1ull << 5,
    SET_ROW_ACTIVE       = 1ull << 6,
    SET_ROW_ACTIVE_TEXT  = 1ull << 7,
    SET_DIVIDER          = 1ull << 8,
    SET_FOCUS_BORDER     = 1ull << 9,
    SET_MODAL            = 1ull << 10,
    SET_CODE_BG          = 1ull << 11,
    SET_TEXT             = 1ull << 12,
    SET_TEXT_DIM         = 1ull << 13,
    SET_TEXT_ON_ACCENT   = 1ull << 14,
    SET_ACCENT_SELF      = 1ull << 15,
    SET_ACCENT_PEER      = 1ull << 16,
    SET_CURSOR           = 1ull << 17,
    SET_LINK             = 1ull << 18,
    SET_LINK_HOVER       = 1ull << 19,
    SET_SELECTION        = 1ull << 20,
    SET_STATUS_OK        = 1ull << 21,
    SET_STATUS_WAIT      = 1ull << 22,
    SET_STATUS_ERROR     = 1ull << 23,
    SET_BADGE            = 1ull << 24,
    SET_BUTTON           = 1ull << 25,
    SET_BUTTON_HOVER     = 1ull << 26,
    SET_BUTTON_QUIET     = 1ull << 27,
};

enum {
    SYN_KEYWORD  = 1u << 0,
    SYN_STRING   = 1u << 1,
    SYN_COMMENT  = 1u << 2,
    SYN_NUMBER   = 1u << 3,
    SYN_FUNCTION = 1u << 4,
    SYN_TYPE     = 1u << 5,
    SYN_OPERATOR = 1u << 6,
    SYN_VARIABLE = 1u << 7,
    SYN_DIFF_ADD = 1u << 8,
    SYN_DIFF_DEL = 1u << 9,
};

typedef enum {
    TYPE_HINT_NONE,
    TYPE_HINT_DARK,
    TYPE_HINT_LIGHT,
    TYPE_HINT_HC_DARK,
    TYPE_HINT_HC_LIGHT,
} ThemeTypeHint;

typedef struct {
    UiTheme parsed;
    uint64_t color_mask;
    uint32_t syntax_mask;
    ThemeTypeHint type_hint;
    bool has_name;
    bool has_theme_section;
} ThemeParseAccum;

static void accum_set(ThemeParseAccum *a, uint64_t bit, Clay_Color *dst, Clay_Color val, bool overwrite) {
    if (overwrite || (a->color_mask & bit) == 0) {
        *dst = val;
        a->color_mask |= bit;
    }
}

static void accum_apply_color_key(ThemeParseAccum *a, StrSlice key, Clay_Color c) {
    UiTheme *t = &a->parsed;
    if (str_equals(key, str_from_cstr("editor.background"))) {
        accum_set(a, SET_BG, &t->bg, c, true);
    } else if (str_equals(key, str_from_cstr("sideBar.background"))) {
        accum_set(a, SET_SIDEBAR, &t->sidebar, c, true);
    } else if (str_equals(key, str_from_cstr("activityBar.background"))) {
        accum_set(a, SET_ACTIVITY_BAR, &t->activity_bar, c, true);
    } else if (str_equals(key, str_from_cstr("panel.background")) ||
               str_equals(key, str_from_cstr("titleBar.activeBackground"))) {
        accum_set(a, SET_PANEL, &t->panel, c, str_equals(key, str_from_cstr("panel.background")));
    } else if (str_equals(key, str_from_cstr("input.background"))) {
        accum_set(a, SET_INPUT_BG, &t->input_bg, c, true);
    } else if (str_equals(key, str_from_cstr("list.hoverBackground"))) {
        accum_set(a, SET_ROW_HOVER, &t->row_hover, c, true);
    } else if (str_equals(key, str_from_cstr("list.activeSelectionBackground"))) {
        accum_set(a, SET_ROW_ACTIVE, &t->row_active, c, true);
    } else if (str_equals(key, str_from_cstr("list.activeSelectionForeground"))) {
        accum_set(a, SET_ROW_ACTIVE_TEXT, &t->row_active_text, c, true);
    } else if (str_equals(key, str_from_cstr("sideBar.border")) ||
               str_equals(key, str_from_cstr("panel.border")) ||
               str_equals(key, str_from_cstr("editorGroup.border"))) {
        accum_set(a, SET_DIVIDER, &t->divider, c, str_equals(key, str_from_cstr("sideBar.border")));
    } else if (str_equals(key, str_from_cstr("focusBorder"))) {
        accum_set(a, SET_FOCUS_BORDER, &t->focus_border, c, true);
    } else if (str_equals(key, str_from_cstr("editorWidget.background")) ||
               str_equals(key, str_from_cstr("quickInput.background"))) {
        accum_set(a, SET_MODAL, &t->modal, c, true);
    } else if (str_equals(key, str_from_cstr("textCodeBlock.background"))) {
        accum_set(a, SET_CODE_BG, &t->code_bg, c, true);
    } else if (str_equals(key, str_from_cstr("editor.foreground")) ||
               str_equals(key, str_from_cstr("foreground"))) {
        accum_set(a, SET_TEXT, &t->text, c, str_equals(key, str_from_cstr("editor.foreground")));
    } else if (str_equals(key, str_from_cstr("descriptionForeground")) ||
               str_equals(key, str_from_cstr("sideBarSectionHeader.foreground"))) {
        accum_set(a, SET_TEXT_DIM, &t->text_dim, c, str_equals(key, str_from_cstr("descriptionForeground")));
    } else if (str_equals(key, str_from_cstr("button.foreground"))) {
        accum_set(a, SET_TEXT_ON_ACCENT, &t->text_on_accent, c, true);
    } else if (str_equals(key, str_from_cstr("editorCursor.foreground"))) {
        accum_set(a, SET_CURSOR, &t->cursor, c, true);
    } else if (str_equals(key, str_from_cstr("textLink.foreground"))) {
        accum_set(a, SET_LINK, &t->link, c, true);
    } else if (str_equals(key, str_from_cstr("textLink.activeForeground"))) {
        accum_set(a, SET_LINK_HOVER, &t->link_hover, c, true);
    } else if (str_equals(key, str_from_cstr("editor.selectionBackground"))) {
        if (c.a >= 250.0f) {
            c.a = 170.0f;  // Ensure highlight stays translucent behind text.
        }
        accum_set(a, SET_SELECTION, &t->selection, c, true);
    } else if (str_equals(key, str_from_cstr("badge.background"))) {
        accum_set(a, SET_BADGE, &t->badge, c, true);
    } else if (str_equals(key, str_from_cstr("button.background"))) {
        accum_set(a, SET_BUTTON, &t->button, c, true);
    } else if (str_equals(key, str_from_cstr("button.hoverBackground"))) {
        accum_set(a, SET_BUTTON_HOVER, &t->button_hover, c, true);
    } else if (str_equals(key, str_from_cstr("button.secondaryBackground"))) {
        accum_set(a, SET_BUTTON_QUIET, &t->button_quiet, c, true);
    } else if (str_equals(key, str_from_cstr("terminal.ansiGreen")) ||
               str_equals(key, str_from_cstr("gitDecoration.untrackedResourceForeground"))) {
        accum_set(a, SET_STATUS_OK, &t->status_ok, c, false);
        accum_set(a, SET_ACCENT_SELF, &t->accent_self, c, false);
    } else if (str_equals(key, str_from_cstr("terminal.ansiBlue")) ||
               str_equals(key, str_from_cstr("terminal.ansiCyan"))) {
        accum_set(a, SET_ACCENT_PEER, &t->accent_peer, c, false);
    } else if (str_equals(key, str_from_cstr("editorWarning.foreground")) ||
               str_equals(key, str_from_cstr("terminal.ansiYellow"))) {
        accum_set(a, SET_STATUS_WAIT, &t->status_wait, c, false);
    } else if (str_equals(key, str_from_cstr("errorForeground")) ||
               str_equals(key, str_from_cstr("editorError.foreground"))) {
        accum_set(a, SET_STATUS_ERROR, &t->status_error, c, true);
    }
}

static bool scope_matches(StrSlice scope, const char *prefix) {
    size_t plen = strlen(prefix);
    if (scope.len < plen || memcmp(scope.ptr, prefix, plen) != 0) {
        return false;
    }
    return scope.len == plen || scope.ptr[plen] == '.';
}

static void accum_apply_scope(ThemeParseAccum *a, StrSlice scope, Clay_Color c) {
    // Trim leading/trailing whitespace around comma-separated TextMate scopes.
    while (scope.len > 0 && (scope.ptr[0] == ' ' || scope.ptr[0] == '\t')) {
        scope.ptr++;
        scope.len--;
    }
    while (scope.len > 0 && (scope.ptr[scope.len - 1] == ' ' || scope.ptr[scope.len - 1] == '\t')) {
        scope.len--;
    }
    UiSyntaxColors *syn = &a->parsed.syntax;
    if (scope_matches(scope, "comment") && (a->syntax_mask & SYN_COMMENT) == 0) {
        syn->comment = c;
        a->syntax_mask |= SYN_COMMENT;
    } else if (scope_matches(scope, "string") && (a->syntax_mask & SYN_STRING) == 0) {
        syn->string = c;
        a->syntax_mask |= SYN_STRING;
    } else if ((scope_matches(scope, "keyword.operator") || scope_matches(scope, "punctuation.operator")) &&
               (a->syntax_mask & SYN_OPERATOR) == 0) {
        syn->operator_tok = c;
        a->syntax_mask |= SYN_OPERATOR;
    } else if ((scope_matches(scope, "keyword") || scope_matches(scope, "storage.type")) &&
               (a->syntax_mask & SYN_KEYWORD) == 0) {
        syn->keyword = c;
        a->syntax_mask |= SYN_KEYWORD;
    } else if (scope_matches(scope, "constant.numeric") && (a->syntax_mask & SYN_NUMBER) == 0) {
        syn->number = c;
        a->syntax_mask |= SYN_NUMBER;
    } else if (scope_matches(scope, "entity.name.function") && (a->syntax_mask & SYN_FUNCTION) == 0) {
        syn->function = c;
        a->syntax_mask |= SYN_FUNCTION;
    } else if ((scope_matches(scope, "entity.name.type") || scope_matches(scope, "support.type") ||
                scope_matches(scope, "entity.name.class")) &&
               (a->syntax_mask & SYN_TYPE) == 0) {
        syn->type = c;
        a->syntax_mask |= SYN_TYPE;
    } else if (scope_matches(scope, "variable") && (a->syntax_mask & SYN_VARIABLE) == 0) {
        syn->variable = c;
        a->syntax_mask |= SYN_VARIABLE;
    } else if (scope_matches(scope, "markup.inserted") && (a->syntax_mask & SYN_DIFF_ADD) == 0) {
        syn->diff_add = c;
        a->syntax_mask |= SYN_DIFF_ADD;
    } else if (scope_matches(scope, "markup.deleted") && (a->syntax_mask & SYN_DIFF_DEL) == 0) {
        syn->diff_del = c;
        a->syntax_mask |= SYN_DIFF_DEL;
    }
}

static void accum_apply_scope_list(ThemeParseAccum *a, const char *list, Clay_Color c) {
    const char *p = list;
    while (*p != '\0') {
        const char *comma = strchr(p, ',');
        size_t len = (comma != NULL) ? (size_t)(comma - p) : strlen(p);
        accum_apply_scope(a, str_make(p, len), c);
        if (comma == NULL) {
            break;
        }
        p = comma + 1;
    }
}

static bool parse_colors_object(JsonScanner *s, ThemeParseAccum *a) {
    json_skip_ws(s);
    if (s->pos >= s->len || s->src[s->pos] != '{' || s->depth >= THEME_JSON_MAX_DEPTH) {
        return false;
    }
    s->pos++;
    s->depth++;
    a->has_theme_section = true;
    bool ok = false;
    for (;;) {
        json_skip_ws(s);
        if (s->pos >= s->len) {
            break;
        }
        if (s->src[s->pos] == '}') {
            s->pos++;
            ok = true;
            break;
        }
        char key[96];
        size_t key_len = 0;
        if (!json_parse_string(s, key, sizeof(key), &key_len)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos >= s->len || s->src[s->pos] != ':') {
            break;
        }
        s->pos++;
        json_skip_ws(s);
        if (s->pos < s->len && s->src[s->pos] == '"') {
            char val[32];
            size_t val_len = 0;
            if (!json_parse_string(s, val, sizeof(val), &val_len)) {
                break;
            }
            Clay_Color color = {0};
            if (theme_json_parse_hex_color(str_make(val, val_len), &color)) {
                accum_apply_color_key(a, str_make(key, key_len), color);
            }
        } else if (!json_skip_value(s)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos < s->len && s->src[s->pos] == ',') {
            s->pos++;
            continue;
        }
        if (s->pos < s->len && s->src[s->pos] == '}') {
            s->pos++;
            ok = true;
            break;
        }
        break;
    }
    s->depth--;
    return ok;
}

#define MAX_TOKEN_SCOPES 16u

static bool parse_token_settings(JsonScanner *s, bool *out_has_fg, Clay_Color *out_fg) {
    json_skip_ws(s);
    if (s->pos >= s->len || s->src[s->pos] != '{' || s->depth >= THEME_JSON_MAX_DEPTH) {
        return false;
    }
    s->pos++;
    s->depth++;
    bool ok = false;
    for (;;) {
        json_skip_ws(s);
        if (s->pos >= s->len) {
            break;
        }
        if (s->src[s->pos] == '}') {
            s->pos++;
            ok = true;
            break;
        }
        char key[32];
        size_t key_len = 0;
        if (!json_parse_string(s, key, sizeof(key), &key_len)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos >= s->len || s->src[s->pos] != ':') {
            break;
        }
        s->pos++;
        json_skip_ws(s);
        if (str_equals(str_make(key, key_len), str_from_cstr("foreground")) && s->pos < s->len &&
            s->src[s->pos] == '"') {
            char val[32];
            size_t val_len = 0;
            if (!json_parse_string(s, val, sizeof(val), &val_len)) {
                break;
            }
            if (theme_json_parse_hex_color(str_make(val, val_len), out_fg)) {
                *out_has_fg = true;
            }
        } else if (!json_skip_value(s)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos < s->len && s->src[s->pos] == ',') {
            s->pos++;
            continue;
        }
        if (s->pos < s->len && s->src[s->pos] == '}') {
            s->pos++;
            ok = true;
            break;
        }
        break;
    }
    s->depth--;
    return ok;
}

// Returns 1 if `scope` fit in the slot, 0 if it was too long to keep (a
// truncated scope name would match the wrong tokens).
static size_t theme_json_copy_scope(char *slot, size_t cap, const char *scope) {
    int written = snprintf(slot, cap, "%s", scope);
    return (written >= 0 && (size_t)written < cap) ? 1u : 0u;
}

static bool parse_token_entry(JsonScanner *s, ThemeParseAccum *a) {
    json_skip_ws(s);
    if (s->pos >= s->len || s->src[s->pos] != '{' || s->depth >= THEME_JSON_MAX_DEPTH) {
        return false;
    }
    s->pos++;
    s->depth++;
    char scopes[MAX_TOKEN_SCOPES][96];
    size_t scope_count = 0;
    bool has_fg = false;
    Clay_Color fg = {0};
    bool ok = false;
    for (;;) {
        json_skip_ws(s);
        if (s->pos >= s->len) {
            break;
        }
        if (s->src[s->pos] == '}') {
            s->pos++;
            ok = true;
            break;
        }
        char key[32];
        size_t key_len = 0;
        if (!json_parse_string(s, key, sizeof(key), &key_len)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos >= s->len || s->src[s->pos] != ':') {
            break;
        }
        s->pos++;
        json_skip_ws(s);
        if (str_equals(str_make(key, key_len), str_from_cstr("scope"))) {
            if (s->pos < s->len && s->src[s->pos] == '"') {
                char buf[256];
                size_t len = 0;
                if (!json_parse_string(s, buf, sizeof(buf), &len)) {
                    break;
                }
                if (scope_count < MAX_TOKEN_SCOPES) {
                    scope_count += theme_json_copy_scope(scopes[scope_count], sizeof(scopes[0]), buf);
                }
            } else if (s->pos < s->len && s->src[s->pos] == '[' && s->depth < THEME_JSON_MAX_DEPTH) {
                s->pos++;
                s->depth++;
                bool arr_ok = false;
                for (;;) {
                    json_skip_ws(s);
                    if (s->pos >= s->len) {
                        break;
                    }
                    if (s->src[s->pos] == ']') {
                        s->pos++;
                        arr_ok = true;
                        break;
                    }
                    if (s->src[s->pos] == '"') {
                        char buf[96];
                        if (!json_parse_string(s, buf, sizeof(buf), NULL)) {
                            break;
                        }
                        if (scope_count < MAX_TOKEN_SCOPES) {
                            scope_count += theme_json_copy_scope(scopes[scope_count], sizeof(scopes[0]), buf);
                        }
                    } else if (!json_skip_value(s)) {
                        break;
                    }
                    json_skip_ws(s);
                    if (s->pos < s->len && s->src[s->pos] == ',') {
                        s->pos++;
                        continue;
                    }
                    if (s->pos < s->len && s->src[s->pos] == ']') {
                        s->pos++;
                        arr_ok = true;
                        break;
                    }
                    break;
                }
                s->depth--;
                if (!arr_ok) {
                    break;
                }
            } else if (!json_skip_value(s)) {
                break;
            }
        } else if (str_equals(str_make(key, key_len), str_from_cstr("settings"))) {
            if (s->pos < s->len && s->src[s->pos] == '{') {
                if (!parse_token_settings(s, &has_fg, &fg)) {
                    break;
                }
            } else if (!json_skip_value(s)) {
                break;
            }
        } else if (!json_skip_value(s)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos < s->len && s->src[s->pos] == ',') {
            s->pos++;
            continue;
        }
        if (s->pos < s->len && s->src[s->pos] == '}') {
            s->pos++;
            ok = true;
            break;
        }
        break;
    }
    s->depth--;
    if (ok && has_fg) {
        for (size_t i = 0; i < scope_count; i++) {
            accum_apply_scope_list(a, scopes[i], fg);
        }
    }
    return ok;
}

static bool parse_token_colors_array(JsonScanner *s, ThemeParseAccum *a) {
    json_skip_ws(s);
    if (s->pos >= s->len || s->src[s->pos] != '[' || s->depth >= THEME_JSON_MAX_DEPTH) {
        return false;
    }
    s->pos++;
    s->depth++;
    a->has_theme_section = true;
    bool ok = false;
    for (;;) {
        json_skip_ws(s);
        if (s->pos >= s->len) {
            break;
        }
        if (s->src[s->pos] == ']') {
            s->pos++;
            ok = true;
            break;
        }
        if (s->src[s->pos] == '{') {
            if (!parse_token_entry(s, a)) {
                break;
            }
        } else if (!json_skip_value(s)) {
            break;
        }
        json_skip_ws(s);
        if (s->pos < s->len && s->src[s->pos] == ',') {
            s->pos++;
            continue;
        }
        if (s->pos < s->len && s->src[s->pos] == ']') {
            s->pos++;
            ok = true;
            break;
        }
        break;
    }
    s->depth--;
    return ok;
}

static ThemeTypeHint parse_type_hint(StrSlice val) {
    if (str_equals(val, str_from_cstr("light")) || str_equals(val, str_from_cstr("vs"))) {
        return TYPE_HINT_LIGHT;
    }
    if (str_equals(val, str_from_cstr("dark")) || str_equals(val, str_from_cstr("vs-dark"))) {
        return TYPE_HINT_DARK;
    }
    if (str_equals(val, str_from_cstr("hc")) || str_equals(val, str_from_cstr("hcDark")) ||
        str_equals(val, str_from_cstr("hc-black"))) {
        return TYPE_HINT_HC_DARK;
    }
    if (str_equals(val, str_from_cstr("hcLight")) || str_equals(val, str_from_cstr("hc-light"))) {
        return TYPE_HINT_HC_LIGHT;
    }
    return TYPE_HINT_NONE;
}

static const UiTheme *pick_base_preset(const ThemeParseAccum *a) {
    const char *id = "dark-plus";
    switch (a->type_hint) {
    case TYPE_HINT_LIGHT:    id = "light-plus"; break;
    case TYPE_HINT_DARK:     id = "dark-plus"; break;
    case TYPE_HINT_HC_DARK:  id = "hc-dark"; break;
    case TYPE_HINT_HC_LIGHT: id = "hc-light"; break;
    case TYPE_HINT_NONE:
        if ((a->color_mask & SET_BG) != 0 && ui_theme_luminance(a->parsed.bg) > 140.0f) {
            id = "light-plus";
        }
        break;
    }
    const UiTheme *base = ui_theme_find_preset(str_from_cstr(id));
    return (base != NULL) ? base : ui_theme_preset_at(0);
}

static void finalize_theme(const ThemeParseAccum *a, StrSlice fallback_id, UiTheme *out) {
    *out = *pick_base_preset(a);
    out->is_custom = true;
    theme_json_sanitize_id(fallback_id, out->id);
    if (a->has_name && a->parsed.name[0] != '\0') {
        snprintf(out->name, sizeof(out->name), "%s", a->parsed.name);
    } else {
        snprintf(out->name, sizeof(out->name), "%s", out->id);
    }

    const UiTheme *p = &a->parsed;
    uint64_t m = a->color_mask;
    if (m & SET_BG)              out->bg = p->bg;
    if (m & SET_PANEL)           out->panel = p->panel;
    if (m & SET_SIDEBAR)         out->sidebar = p->sidebar;
    if (m & SET_ACTIVITY_BAR)    out->activity_bar = p->activity_bar;
    if (m & SET_INPUT_BG)        out->input_bg = p->input_bg;
    if (m & SET_ROW_HOVER)       out->row_hover = p->row_hover;
    if (m & SET_ROW_ACTIVE)      out->row_active = p->row_active;
    if (m & SET_ROW_ACTIVE_TEXT) out->row_active_text = p->row_active_text;
    if (m & SET_DIVIDER)         out->divider = p->divider;
    if (m & SET_FOCUS_BORDER)    out->focus_border = p->focus_border;
    if (m & SET_MODAL)           out->modal = p->modal;
    if (m & SET_CODE_BG)         out->code_bg = p->code_bg;
    if (m & SET_TEXT)            out->text = p->text;
    if (m & SET_TEXT_DIM)        out->text_dim = p->text_dim;
    if (m & SET_TEXT_ON_ACCENT)  out->text_on_accent = p->text_on_accent;
    if (m & SET_ACCENT_SELF)     out->accent_self = p->accent_self;
    if (m & SET_ACCENT_PEER)     out->accent_peer = p->accent_peer;
    if (m & SET_CURSOR)          out->cursor = p->cursor;
    if (m & SET_LINK)            out->link = p->link;
    if (m & SET_LINK_HOVER)      out->link_hover = p->link_hover;
    if (m & SET_SELECTION)       out->selection = p->selection;
    if (m & SET_STATUS_OK)       out->status_ok = p->status_ok;
    if (m & SET_STATUS_WAIT)     out->status_wait = p->status_wait;
    if (m & SET_STATUS_ERROR)    out->status_error = p->status_error;
    if (m & SET_BADGE)           out->badge = p->badge;
    if (m & SET_BUTTON)          out->button = p->button;
    if (m & SET_BUTTON_HOVER)    out->button_hover = p->button_hover;
    if (m & SET_BUTTON_QUIET)    out->button_quiet = p->button_quiet;

    // Derive sensible fallbacks when primary surfaces were customized without
    // specifying secondary keys.
    out->is_light = ui_theme_luminance(out->bg) > 140.0f;
    float dir = out->is_light ? -1.0f : 1.0f;
    if ((m & SET_BG) != 0) {
        if ((m & SET_SIDEBAR) == 0)      out->sidebar = shift_color(out->bg, out->is_light ? -10.0f : -6.0f);
        if ((m & SET_PANEL) == 0)        out->panel = shift_color(out->bg, out->is_light ? -12.0f : -8.0f);
        if ((m & SET_ACTIVITY_BAR) == 0) out->activity_bar = shift_color(out->bg, out->is_light ? -18.0f : -12.0f);
        if ((m & SET_INPUT_BG) == 0)     out->input_bg = shift_color(out->bg, dir * 16.0f);
        if ((m & SET_ROW_HOVER) == 0)    out->row_hover = shift_color(out->sidebar, dir * 14.0f);
        if ((m & SET_DIVIDER) == 0)      out->divider = shift_color(out->bg, dir * 24.0f);
        if ((m & SET_MODAL) == 0)        out->modal = shift_color(out->bg, out->is_light ? -6.0f : 8.0f);
        if ((m & SET_CODE_BG) == 0)      out->code_bg = shift_color(out->bg, -10.0f);
        if ((m & SET_BUTTON_QUIET) == 0) out->button_quiet = shift_color(out->bg, dir * 20.0f);
    }
    if ((m & SET_TEXT) != 0 && (m & SET_TEXT_DIM) == 0) {
        out->text_dim = blend_color(out->text, out->bg, 0.38f);
    }
    if ((m & SET_BUTTON) != 0) {
        if ((m & SET_BUTTON_HOVER) == 0)   out->button_hover = shift_color(out->button, dir * 18.0f);
        if ((m & SET_TEXT_ON_ACCENT) == 0) out->text_on_accent = ui_theme_contrast_text(out->button);
    }
    if ((m & SET_ROW_ACTIVE) != 0 && (m & SET_ROW_ACTIVE_TEXT) == 0) {
        out->row_active_text = ui_theme_contrast_text(out->row_active);
    }
    if ((m & SET_LINK) != 0 && (m & SET_LINK_HOVER) == 0) {
        out->link_hover = shift_color(out->link, dir * 24.0f);
    }

    uint32_t sm = a->syntax_mask;
    if (sm & SYN_KEYWORD)  out->syntax.keyword = p->syntax.keyword;
    if (sm & SYN_STRING)   out->syntax.string = p->syntax.string;
    if (sm & SYN_COMMENT)  out->syntax.comment = p->syntax.comment;
    if (sm & SYN_NUMBER)   out->syntax.number = p->syntax.number;
    if (sm & SYN_FUNCTION) out->syntax.function = p->syntax.function;
    if (sm & SYN_TYPE)     out->syntax.type = p->syntax.type;
    if (sm & SYN_OPERATOR) out->syntax.operator_tok = p->syntax.operator_tok;
    if (sm & SYN_VARIABLE) out->syntax.variable = p->syntax.variable;
    if (sm & SYN_DIFF_ADD) out->syntax.diff_add = p->syntax.diff_add;
    if (sm & SYN_DIFF_DEL) out->syntax.diff_del = p->syntax.diff_del;
}

ErrCode theme_json_parse(StrSlice json, StrSlice fallback_id, UiTheme *out_theme) {
    if (json.ptr == NULL || out_theme == NULL) {
        return ERR_INVALID_ARG;
    }
    if (json.len == 0 || json.len > THEME_JSON_MAX_BYTES) {
        return ERR_FRAME_TOO_LARGE;
    }
    if (!utf8_is_valid(json.ptr, json.len)) {
        return ERR_INVALID_UTF8;
    }
    JsonScanner s = {.src = json.ptr, .len = json.len, .pos = 0, .depth = 0};
    // Skip optional UTF-8 BOM.
    if (s.len >= 3 && (uint8_t)s.src[0] == 0xEFu && (uint8_t)s.src[1] == 0xBBu &&
        (uint8_t)s.src[2] == 0xBFu) {
        s.pos = 3;
    }
    json_skip_ws(&s);
    if (s.pos >= s.len || s.src[s.pos] != '{') {
        return ERR_MALFORMED_PACKET;
    }
    s.pos++;
    s.depth = 1;

    ThemeParseAccum accum = {0};
    bool ok = false;
    for (;;) {
        json_skip_ws(&s);
        if (s.pos >= s.len) {
            break;
        }
        if (s.src[s.pos] == '}') {
            s.pos++;
            ok = true;
            break;
        }
        char key[64];
        size_t key_len = 0;
        if (!json_parse_string(&s, key, sizeof(key), &key_len)) {
            break;
        }
        json_skip_ws(&s);
        if (s.pos >= s.len || s.src[s.pos] != ':') {
            break;
        }
        s.pos++;
        json_skip_ws(&s);
        StrSlice k = str_make(key, key_len);
        if (str_equals(k, str_from_cstr("name")) && s.pos < s.len && s.src[s.pos] == '"') {
            if (!json_parse_string(&s, accum.parsed.name, sizeof(accum.parsed.name), NULL)) {
                break;
            }
            accum.has_name = true;
        } else if ((str_equals(k, str_from_cstr("type")) || str_equals(k, str_from_cstr("base"))) &&
                   s.pos < s.len && s.src[s.pos] == '"') {
            char tv[32];
            size_t tv_len = 0;
            if (!json_parse_string(&s, tv, sizeof(tv), &tv_len)) {
                break;
            }
            ThemeTypeHint hint = parse_type_hint(str_make(tv, tv_len));
            if (hint != TYPE_HINT_NONE) {
                accum.type_hint = hint;
            }
        } else if (str_equals(k, str_from_cstr("colors")) && s.pos < s.len && s.src[s.pos] == '{') {
            if (!parse_colors_object(&s, &accum)) {
                break;
            }
        } else if (str_equals(k, str_from_cstr("tokenColors")) && s.pos < s.len && s.src[s.pos] == '[') {
            if (!parse_token_colors_array(&s, &accum)) {
                break;
            }
        } else if (!json_skip_value(&s)) {
            break;
        }
        json_skip_ws(&s);
        if (s.pos < s.len && s.src[s.pos] == ',') {
            s.pos++;
            continue;
        }
        if (s.pos < s.len && s.src[s.pos] == '}') {
            s.pos++;
            ok = true;
            break;
        }
        break;
    }
    if (!ok) {
        return ERR_MALFORMED_PACKET;
    }
    json_skip_ws(&s);
    if (s.pos != s.len || !accum.has_theme_section) {
        return ERR_MALFORMED_PACKET;
    }
    finalize_theme(&accum, fallback_id, out_theme);
    return ERR_OK;
}

ErrCode theme_json_load_file(const char *path, StrSlice fallback_id, UiTheme *out_theme) {
    if (path == NULL || out_theme == NULL) {
        return ERR_INVALID_ARG;
    }
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info)) {
        return ERR_NOT_FOUND;
    }
    if (info.type != SDL_PATHTYPE_FILE || info.size <= 0 ||
        (uint64_t)info.size > THEME_JSON_MAX_BYTES) {
        return ERR_FRAME_TOO_LARGE;
    }
    size_t size = (size_t)info.size;
    char *buf = malloc(size);
    if (buf == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_IO;
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (io != NULL) {
        size_t got = SDL_ReadIO(io, buf, size);
        SDL_CloseIO(io);
        if (got == size) {
            err = theme_json_parse(str_make(buf, size), fallback_id, out_theme);
        }
    }
    free(buf);
    buf = NULL;
    return err;
}
