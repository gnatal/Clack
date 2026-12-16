#include "core/json.h"

#include <string.h>

#include "core/str.h"

typedef struct {
    const char *text;
    size_t len;
    size_t pos;
    JsonToken *tokens;
    size_t cap;
    size_t count;
} JsonParser;

static void json_skip_ws(JsonParser *p) {
    while (p->pos < p->len) {
        char c = p->text[p->pos];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            return;
        }
        p->pos++;
    }
}

static ErrCode json_new_token(JsonParser *p, JsonType type, size_t start, uint32_t *out_index) {
    if (p->count >= p->cap) {
        return ERR_TOO_LARGE;
    }
    JsonToken *t = &p->tokens[p->count];
    memset(t, 0, sizeof(*t));
    t->type = type;
    t->start = (uint32_t)start;
    *out_index = (uint32_t)p->count;
    p->count++;
    return ERR_OK;
}

static bool json_is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static ErrCode json_parse_string(JsonParser *p) {
    p->pos++;  // Opening quote.
    uint32_t index = 0;
    ErrCode err = json_new_token(p, JSON_STRING, p->pos, &index);
    while (err == ERR_OK && p->pos < p->len) {
        unsigned char c = (unsigned char)p->text[p->pos];
        if (c == '"') {
            p->tokens[index].end = (uint32_t)p->pos;
            p->tokens[index].next = (uint32_t)p->count;
            p->pos++;
            return ERR_OK;
        }
        if (c < 0x20u) {
            return ERR_MALFORMED_PACKET;  // Raw control characters are not JSON.
        }
        if (c == '\\') {
            if (p->pos + 1u >= p->len) {
                return ERR_MALFORMED_PACKET;
            }
            char e = p->text[p->pos + 1u];
            if (e == 'u') {
                if (p->pos + 5u >= p->len) {
                    return ERR_MALFORMED_PACKET;
                }
                for (size_t i = 2; i < 6; i++) {
                    if (!json_is_hex(p->text[p->pos + i])) {
                        return ERR_MALFORMED_PACKET;
                    }
                }
                p->pos += 6u;
                continue;
            }
            if (strchr("\"\\/bfnrt", e) == NULL || e == '\0') {
                return ERR_MALFORMED_PACKET;
            }
            p->pos += 2u;
            continue;
        }
        p->pos++;
    }
    return (err != ERR_OK) ? err : ERR_MALFORMED_PACKET;
}

static size_t json_skip_digits(const JsonParser *p, size_t pos) {
    while (pos < p->len && p->text[pos] >= '0' && p->text[pos] <= '9') {
        pos++;
    }
    return pos;
}

static ErrCode json_parse_number(JsonParser *p) {
    size_t start = p->pos;
    size_t pos = p->pos;
    if (pos < p->len && p->text[pos] == '-') {
        pos++;
    }
    if (pos >= p->len || p->text[pos] < '0' || p->text[pos] > '9') {
        return ERR_MALFORMED_PACKET;
    }
    pos = (p->text[pos] == '0') ? pos + 1u : json_skip_digits(p, pos);
    if (pos < p->len && p->text[pos] == '.') {
        size_t after = json_skip_digits(p, pos + 1u);
        if (after == pos + 1u) {
            return ERR_MALFORMED_PACKET;
        }
        pos = after;
    }
    if (pos < p->len && (p->text[pos] == 'e' || p->text[pos] == 'E')) {
        pos++;
        if (pos < p->len && (p->text[pos] == '+' || p->text[pos] == '-')) {
            pos++;
        }
        size_t after = json_skip_digits(p, pos);
        if (after == pos) {
            return ERR_MALFORMED_PACKET;
        }
        pos = after;
    }
    uint32_t index = 0;
    ErrCode err = json_new_token(p, JSON_NUMBER, start, &index);
    if (err == ERR_OK) {
        p->tokens[index].end = (uint32_t)pos;
        p->tokens[index].next = (uint32_t)p->count;
        p->pos = pos;
    }
    return err;
}

static ErrCode json_parse_literal(JsonParser *p, const char *word, JsonType type) {
    size_t n = strlen(word);
    if (p->len - p->pos < n || memcmp(p->text + p->pos, word, n) != 0) {
        return ERR_MALFORMED_PACKET;
    }
    uint32_t index = 0;
    ErrCode err = json_new_token(p, type, p->pos, &index);
    if (err == ERR_OK) {
        p->pos += n;
        p->tokens[index].end = (uint32_t)p->pos;
        p->tokens[index].next = (uint32_t)p->count;
    }
    return err;
}

static ErrCode json_parse_value(JsonParser *p, uint32_t depth);

// Same key text (still escaped) seen before among the object's members?
static bool json_key_is_duplicate(const JsonParser *p, uint32_t object, uint32_t key) {
    uint32_t at = object + 1u;
    const JsonToken *k = &p->tokens[key];
    while (at < key) {
        const JsonToken *other = &p->tokens[at];
        if (other->end - other->start == k->end - k->start &&
            memcmp(p->text + other->start, p->text + k->start, k->end - k->start) == 0) {
            return true;
        }
        at = p->tokens[at + 1u].next;  // Skip the member's value subtree.
    }
    return false;
}

static ErrCode json_parse_container(JsonParser *p, uint32_t depth, bool is_object) {
    uint32_t index = 0;
    ErrCode err = json_new_token(p, is_object ? JSON_OBJECT : JSON_ARRAY, p->pos, &index);
    p->pos++;
    json_skip_ws(p);
    char close = is_object ? '}' : ']';
    if (err == ERR_OK && p->pos < p->len && p->text[p->pos] == close) {
        p->pos++;
        p->tokens[index].end = (uint32_t)p->pos;
        p->tokens[index].next = (uint32_t)p->count;
        return ERR_OK;
    }
    while (err == ERR_OK) {
        json_skip_ws(p);
        if (is_object) {
            if (p->pos >= p->len || p->text[p->pos] != '"') {
                return ERR_MALFORMED_PACKET;
            }
            uint32_t key = (uint32_t)p->count;
            err = json_parse_string(p);
            if (err == ERR_OK && json_key_is_duplicate(p, index, key)) {
                return ERR_MALFORMED_PACKET;
            }
            json_skip_ws(p);
            if (err != ERR_OK || p->pos >= p->len || p->text[p->pos] != ':') {
                return (err != ERR_OK) ? err : ERR_MALFORMED_PACKET;
            }
            p->pos++;
        }
        err = (err == ERR_OK) ? json_parse_value(p, depth + 1u) : err;
        if (err != ERR_OK) {
            return err;
        }
        p->tokens[index].size++;
        json_skip_ws(p);
        if (p->pos < p->len && p->text[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->text[p->pos] == close) {
            p->pos++;
            p->tokens[index].end = (uint32_t)p->pos;
            p->tokens[index].next = (uint32_t)p->count;
            return ERR_OK;
        }
        return ERR_MALFORMED_PACKET;
    }
    return err;
}

static ErrCode json_parse_value(JsonParser *p, uint32_t depth) {
    if (depth > JSON_MAX_DEPTH) {
        return ERR_TOO_LARGE;
    }
    json_skip_ws(p);
    if (p->pos >= p->len) {
        return ERR_MALFORMED_PACKET;
    }
    switch (p->text[p->pos]) {
    case '{': return json_parse_container(p, depth, true);
    case '[': return json_parse_container(p, depth, false);
    case '"': return json_parse_string(p);
    case 't': return json_parse_literal(p, "true", JSON_BOOL);
    case 'f': return json_parse_literal(p, "false", JSON_BOOL);
    case 'n': return json_parse_literal(p, "null", JSON_NULL);
    default:  return json_parse_number(p);
    }
}

ErrCode json_parse(const char *text, size_t len, JsonToken *tokens, size_t cap, size_t *out_count) {
    if (text == NULL || tokens == NULL || out_count == NULL || len > UINT32_MAX - 1u) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    if (!utf8_is_valid(text, len)) {
        return ERR_INVALID_UTF8;
    }
    JsonParser p = {.text = text, .len = len, .tokens = tokens, .cap = cap};
    ErrCode err = json_parse_value(&p, 0);
    json_skip_ws(&p);
    if (err == ERR_OK && p.pos != len) {
        err = ERR_MALFORMED_PACKET;  // Trailing garbage.
    }
    if (err == ERR_OK) {
        *out_count = p.count;
    }
    return err;
}

int32_t json_object_find(const char *text, const JsonToken *tokens, size_t count, int32_t object, const char *key) {
    if (object < 0 || (size_t)object >= count || tokens[object].type != JSON_OBJECT) {
        return -1;
    }
    uint32_t at = (uint32_t)object + 1u;
    for (uint32_t i = 0; i < tokens[object].size && at + 1u < count; i++) {
        if (json_string_equals(text, &tokens[at], key)) {
            return (int32_t)(at + 1u);
        }
        at = tokens[at + 1u].next;
    }
    return -1;
}

int32_t json_array_at(const JsonToken *tokens, size_t count, int32_t array, uint32_t i) {
    if (array < 0 || (size_t)array >= count || tokens[array].type != JSON_ARRAY || i >= tokens[array].size) {
        return -1;
    }
    uint32_t at = (uint32_t)array + 1u;
    for (uint32_t k = 0; k < i && at < count; k++) {
        at = tokens[at].next;
    }
    return (at < count) ? (int32_t)at : -1;
}

static uint32_t json_hex4(const char *s) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4u; i++) {
        char c = s[i];
        uint32_t d = 0;
        if (c >= '0' && c <= '9') {
            d = (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = (uint32_t)(c - 'a' + 10);
        } else {
            d = (uint32_t)(c - 'A' + 10);  // json_parse_string checked it is hex.
        }
        v = (v << 4u) | d;
    }
    return v;
}

static size_t json_put_utf8(uint32_t cp, char out[4]) {
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

// One \u escape (with its surrogate pair) at s[i] ('\\'); advances *i.
static ErrCode json_decode_u(const char *s, size_t end, size_t *i, uint32_t *out_cp) {
    uint32_t cp = json_hex4(s + *i + 2u);
    *i += 6u;
    if (cp >= 0xDC00u && cp <= 0xDFFFu) {
        return ERR_INVALID_UTF8;  // A lone low surrogate.
    }
    if (cp >= 0xD800u && cp <= 0xDBFFu) {
        if (*i + 6u > end || s[*i] != '\\' || s[*i + 1u] != 'u') {
            return ERR_INVALID_UTF8;
        }
        uint32_t lo = json_hex4(s + *i + 2u);
        if (lo < 0xDC00u || lo > 0xDFFFu) {
            return ERR_INVALID_UTF8;
        }
        *i += 6u;
        cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
    }
    *out_cp = cp;
    return (cp == 0) ? ERR_INVALID_UTF8 : ERR_OK;  // No embedded NULs.
}

static char json_simple_escape(char e) {
    switch (e) {
    case 'b': return '\b';
    case 'f': return '\f';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    default:  return e;  // '"', '\\', '/'
    }
}

ErrCode json_string_decode(const char *text, const JsonToken *token, char *out, size_t cap, size_t *out_len) {
    if (text == NULL || token == NULL || out == NULL || cap == 0 || token->type != JSON_STRING) {
        return ERR_INVALID_ARG;
    }
    size_t n = 0;
    size_t i = token->start;
    while (i < token->end) {
        char bytes[4];
        size_t add = 1;
        if (text[i] != '\\') {
            bytes[0] = text[i++];
        } else if (text[i + 1u] == 'u') {
            uint32_t cp = 0;
            ErrCode err = json_decode_u(text, token->end, &i, &cp);
            if (err != ERR_OK) {
                return err;
            }
            add = json_put_utf8(cp, bytes);
        } else {
            bytes[0] = json_simple_escape(text[i + 1u]);
            i += 2u;
        }
        if (n + add >= cap) {
            return ERR_BUFFER_TOO_SMALL;
        }
        memcpy(out + n, bytes, add);
        n += add;
    }
    out[n] = '\0';
    if (out_len != NULL) {
        *out_len = n;
    }
    return ERR_OK;
}

bool json_string_equals(const char *text, const JsonToken *token, const char *literal) {
    if (token->type != JSON_STRING) {
        return false;
    }
    size_t n = strlen(literal);
    // Keys we look up never need escapes; an escaped key simply does not match.
    return token->end - token->start == n && memcmp(text + token->start, literal, n) == 0;
}

ErrCode json_int64(const char *text, const JsonToken *token, int64_t *out) {
    if (token->type != JSON_NUMBER) {
        return ERR_MALFORMED_PACKET;
    }
    size_t i = token->start;
    bool is_negative = text[i] == '-';
    i += is_negative ? 1u : 0u;
    uint64_t v = 0;
    for (; i < token->end; i++) {
        char c = text[i];
        if (c < '0' || c > '9') {
            return ERR_MALFORMED_PACKET;  // A fraction or exponent.
        }
        uint64_t d = (uint64_t)(c - '0');
        if (v > (UINT64_MAX - d) / 10u) {
            return ERR_TOO_LARGE;
        }
        v = v * 10u + d;
    }
    if (v > (uint64_t)INT64_MAX) {
        return ERR_TOO_LARGE;  // INT64_MIN itself is refused too; no claim needs it.
    }
    *out = is_negative ? -(int64_t)v : (int64_t)v;
    return ERR_OK;
}

ErrCode json_bool(const char *text, const JsonToken *token, bool *out) {
    if (token->type != JSON_BOOL) {
        return ERR_MALFORMED_PACKET;
    }
    *out = text[token->start] == 't';
    return ERR_OK;
}
