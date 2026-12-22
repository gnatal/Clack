#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hub/config/config.h"
#include "hub/config/config_internal.h"
#include "platform/plat_fs.h"
#include "platform/plat_net.h"

typedef struct {
    StrSlice rest;
    uint32_t line_no;
    char section[CONFIG_MAX_KEY_BYTES + 1];
    uint64_t seen_sections;
    bool seen_settings[SET_COUNT];
    char *error;
} TomlParser;

static void toml_skip_ws(StrSlice *s) {
    while (s->len > 0 && (s->ptr[0] == ' ' || s->ptr[0] == '\t')) {
        s->ptr++;
        s->len--;
    }
}

static bool toml_at_line_end(StrSlice s) {
    toml_skip_ws(&s);
    return s.len == 0 || s.ptr[0] == '#';
}

static bool toml_is_key_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static StrSlice toml_take_key(StrSlice *s) {
    size_t n = 0;
    while (n < s->len && toml_is_key_char(s->ptr[n])) {
        n++;
    }
    StrSlice key = str_make(s->ptr, n);
    s->ptr += n;
    s->len -= n;
    return key;
}

static void toml_fail(TomlParser *p, const char *what) {
    if (p->error != NULL) {
        snprintf(p->error, CONFIG_MAX_ERROR_BYTES, "line %u: %s", p->line_no, what);
    }
}

static bool toml_take_string(StrSlice *s, char *out, size_t cap, size_t *out_len) {
    char quote = s->ptr[0];
    size_t n = 0;
    size_t i = 1;
    while (i < s->len && s->ptr[i] != quote) {
        char c = s->ptr[i];
        if (quote == '"' && c == '\\') {
            if (i + 1 >= s->len || (s->ptr[i + 1] != '"' && s->ptr[i + 1] != '\\')) {
                return false;
            }
            i++;
            c = s->ptr[i];
        }
        if (n + 1 >= cap) {
            return false;
        }
        out[n] = c;
        n++;
        i++;
    }
    if (i >= s->len) {
        return false;
    }
    out[n] = '\0';
    *out_len = n;
    s->ptr += i + 1;
    s->len -= i + 1;
    return utf8_is_valid(out, n) && !str_has_control_chars(str_make(out, n), false);
}

static bool toml_take_array(StrSlice *s, ConfigValue *v) {
    s->ptr++;
    s->len--;
    v->type = VALUE_STRING_ARRAY;
    for (;;) {
        toml_skip_ws(s);
        if (s->len > 0 && s->ptr[0] == ']') {
            s->ptr++;
            s->len--;
            return true;
        }
        bool is_quote = s->len > 0 && (s->ptr[0] == '"' || s->ptr[0] == '\'');
        if (!is_quote || v->item_count >= CONFIG_MAX_ARRAY_ITEMS) {
            return false;
        }
        size_t len = 0;
        if (!toml_take_string(s, v->items[v->item_count], sizeof(v->items[0]), &len) || len == 0) {
            return false;
        }
        v->item_count++;
        toml_skip_ws(s);
        if (s->len > 0 && s->ptr[0] == ',') {
            s->ptr++;
            s->len--;
        } else if (s->len == 0 || s->ptr[0] != ']') {
            return false;
        }
    }
}

static bool toml_take_value(StrSlice *s, ConfigValue *v) {
    if (s->len == 0) {
        return false;
    }
    char c = s->ptr[0];
    if (c == '"' || c == '\'') {
        v->type = VALUE_STRING;
        return toml_take_string(s, v->text, sizeof(v->text), &v->len);
    }
    if (c == '[') {
        return toml_take_array(s, v);
    }
    StrSlice word = toml_take_key(s);
    if (config_parse_uint(word, &v->integer)) {
        v->type = VALUE_INTEGER;
        return true;
    }
    v->type = VALUE_BOOL;
    return (str_equals(word, str_from_cstr("true")) || str_equals(word, str_from_cstr("false"))) &&
           config_parse_bool(word, &v->boolean);
}

static int32_t toml_section_index(StrSlice name) {
    for (size_t i = 0; i < SET_COUNT; i++) {
        if (str_equals(name, str_from_cstr(CONFIG_SETTINGS[i].section))) {
            return (int32_t)i;
        }
    }
    return -1;
}

static bool toml_parse_header(TomlParser *p, StrSlice s) {
    s.ptr++;
    s.len--;
    toml_skip_ws(&s);
    StrSlice name = toml_take_key(&s);
    toml_skip_ws(&s);
    int32_t index = toml_section_index(name);
    if (s.len == 0 || s.ptr[0] != ']' || index < 0) {
        toml_fail(p, "unknown or malformed [section]");
        return false;
    }
    s.ptr++;
    s.len--;
    uint64_t bit = (uint64_t)1u << (uint32_t)index;
    if ((p->seen_sections & bit) != 0 || !toml_at_line_end(s)) {
        toml_fail(p, "duplicate or malformed [section]");
        return false;
    }
    p->seen_sections |= bit;
    memcpy(p->section, name.ptr, name.len);
    p->section[name.len] = '\0';
    return true;
}

static const Setting *toml_find_setting(const char *section, StrSlice key) {
    for (size_t i = 0; i < SET_COUNT; i++) {
        if (strcmp(section, CONFIG_SETTINGS[i].section) == 0 && str_equals(key, str_from_cstr(CONFIG_SETTINGS[i].key))) {
            return &CONFIG_SETTINGS[i];
        }
    }
    return NULL;
}

static bool toml_parse_assignment(TomlParser *p, StrSlice s, ServerConfig *config, ConfigValue *v) {
    StrSlice key = toml_take_key(&s);
    const Setting *setting = toml_find_setting(p->section, key);
    if (key.len == 0 || setting == NULL) {
        toml_fail(p, "unknown key");
        return false;
    }
    toml_skip_ws(&s);
    if (s.len == 0 || s.ptr[0] != '=') {
        toml_fail(p, "expected '='");
        return false;
    }
    s.ptr++;
    s.len--;
    toml_skip_ws(&s);
    memset(v, 0, sizeof(*v));
    if (!toml_take_value(&s, v) || !toml_at_line_end(s)) {
        toml_fail(p, "malformed value");
        return false;
    }
    if (p->seen_settings[setting->id]) {
        toml_fail(p, "duplicate key");
        return false;
    }
    p->seen_settings[setting->id] = true;
    if (!config_store(setting, v, config)) {
        toml_fail(p, "invalid value (wrong type or out of range)");
        return false;
    }
    return true;
}

static bool toml_parse_line(TomlParser *p, StrSlice line, ServerConfig *config, ConfigValue *v) {
    if (line.len > 0 && line.ptr[line.len - 1] == '\r') {
        line.len--;
    }
    if (line.len > CONFIG_MAX_LINE_BYTES) {
        toml_fail(p, "line too long");
        return false;
    }
    toml_skip_ws(&line);
    if (line.len == 0 || line.ptr[0] == '#') {
        return true;
    }
    if (line.ptr[0] == '[') {
        return toml_parse_header(p, line);
    }
    return toml_parse_assignment(p, line, config, v);
}

ErrCode server_config_apply_toml(StrSlice text, ServerConfig *config, char error[CONFIG_MAX_ERROR_BYTES]) {
    if (config == NULL || text.len > CONFIG_MAX_FILE_BYTES || (text.ptr == NULL && text.len > 0)) {
        config_error(error, "file too large", "config");
        return ERR_CONFIG;
    }
    if (!utf8_is_valid(text.ptr, text.len)) {
        config_error(error, "not valid UTF-8", "config");
        return ERR_CONFIG;
    }
    TomlParser p = {.error = error};
    ConfigValue *v = calloc(1, sizeof(*v));
    if (v == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = ERR_OK;
    size_t start = 0;
    for (size_t i = 0; i <= text.len && err == ERR_OK; i++) {
        if (i < text.len && text.ptr[i] != '\n') {
            continue;
        }
        p.line_no++;
        if (!toml_parse_line(&p, str_make(text.ptr + start, i - start), config, v)) {
            err = ERR_CONFIG;
        }
        start = i + 1;
    }
    free(v);
    v = NULL;
    return err;
}
