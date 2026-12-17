#include "core/i18n.h"

#include <stdlib.h>
#include <string.h>

#include "core/json.h"

#define I18N_MAX_TOKENS (I18N_MAX_ENTRIES * 2u + 64u)
#define I18N_MAX_SPEC   16u  // Longest printf conversion we compare ("%-08.3llu").

typedef struct {
    const char *key;
    const char *value;
} I18nEntry;

struct I18nCatalog {
    I18nEntry *entries;  // Sorted by key.
    size_t count;
    char *strings;       // Every key and value, NUL-terminated, back to back.
    char language[I18N_LANG_MAX];
    char name[I18N_NAME_MAX];
    bool is_rtl;
};

// ---------------------------------------------------------------------------
// Validation helpers
// ---------------------------------------------------------------------------

static bool i18n_is_alpha(char c, bool upper) {
    return upper ? (c >= 'A' && c <= 'Z') : (c >= 'a' && c <= 'z');
}

bool i18n_lang_is_valid(StrSlice tag) {
    // primary: 2-3 lowercase; optional subtags: 2-4 letters, '-' separated.
    if (tag.ptr == NULL || tag.len < 2u || tag.len >= I18N_LANG_MAX) {
        return false;
    }
    size_t i = 0;
    while (i < tag.len && i18n_is_alpha(tag.ptr[i], false)) {
        i++;
    }
    if (i < 2u || i > 3u) {
        return false;
    }
    while (i < tag.len) {
        if (tag.ptr[i] != '-') {
            return false;
        }
        size_t start = ++i;
        while (i < tag.len && (i18n_is_alpha(tag.ptr[i], false) || i18n_is_alpha(tag.ptr[i], true))) {
            i++;
        }
        if (i - start < 2u || i - start > 4u) {
            return false;
        }
    }
    return true;
}

// Copies the next conversion spec ("%5.2f") into out; returns the position
// after it, or NULL at the end of the string.
static const char *i18n_next_spec(const char *s, char out[I18N_MAX_SPEC]) {
    while (*s != '\0') {
        if (s[0] != '%') {
            s++;
            continue;
        }
        if (s[1] == '%') {
            s += 2;
            continue;
        }
        size_t n = 0;
        out[n++] = *s++;
        while (*s != '\0' && strchr("-+ #0123456789.*hlLjzt", *s) != NULL && n + 2u < I18N_MAX_SPEC) {
            out[n++] = *s++;
        }
        if (*s != '\0') {
            out[n++] = *s++;  // The conversion letter itself.
        }
        out[n] = '\0';
        return s;
    }
    return NULL;
}

bool i18n_formats_match(const char *a, const char *b) {
    char spec_a[I18N_MAX_SPEC];
    char spec_b[I18N_MAX_SPEC];
    for (;;) {
        a = i18n_next_spec(a, spec_a);
        b = i18n_next_spec(b, spec_b);
        if (a == NULL || b == NULL) {
            return a == NULL && b == NULL;
        }
        if (strcmp(spec_a, spec_b) != 0) {
            return false;
        }
    }
}

static bool i18n_text_is_clean(const char *s, size_t len) {
    if (len == 0 || len >= I18N_MAX_STRING_BYTES || !utf8_is_valid(s, len)) {
        return false;
    }
    return !str_has_control_chars(str_make(s, len), true);
}

// ---------------------------------------------------------------------------
// Parse
// ---------------------------------------------------------------------------

static ErrCode i18n_read_meta(const char *text, const JsonToken *t, size_t n, int32_t meta, I18nCatalog *cat) {
    int32_t lang = json_object_find(text, t, n, meta, "language");
    int32_t name = json_object_find(text, t, n, meta, "name");
    int32_t dir = json_object_find(text, t, n, meta, "direction");
    size_t len = 0;
    if (lang < 0 || t[lang].type != JSON_STRING ||
        json_string_decode(text, &t[lang], cat->language, sizeof(cat->language), &len) != ERR_OK ||
        !i18n_lang_is_valid(str_make(cat->language, len))) {
        return ERR_MALFORMED_PACKET;
    }
    if (name >= 0 && (t[name].type != JSON_STRING ||
                      json_string_decode(text, &t[name], cat->name, sizeof(cat->name), &len) != ERR_OK ||
                      !i18n_text_is_clean(cat->name, len))) {
        return ERR_MALFORMED_PACKET;
    }
    if (dir >= 0) {
        if (t[dir].type != JSON_STRING) {
            return ERR_MALFORMED_PACKET;
        }
        cat->is_rtl = json_string_equals(text, &t[dir], "rtl");
        if (!cat->is_rtl && !json_string_equals(text, &t[dir], "ltr")) {
            return ERR_MALFORMED_PACKET;
        }
    }
    return ERR_OK;
}

static int i18n_entry_cmp(const void *a, const void *b) {
    return strcmp(((const I18nEntry *)a)->key, ((const I18nEntry *)b)->key);
}

// Decodes one string into the blob at *pos.
static ErrCode i18n_take_string(const char *text, const JsonToken *tok, char *blob, size_t cap, size_t *pos,
                                const char **out) {
    if (tok->type != JSON_STRING) {
        return ERR_MALFORMED_PACKET;
    }
    size_t len = 0;
    size_t room = cap - *pos;
    if (room > I18N_MAX_STRING_BYTES) {
        room = I18N_MAX_STRING_BYTES;
    }
    ErrCode err = json_string_decode(text, tok, &blob[*pos], room, &len);
    if (err != ERR_OK || !i18n_text_is_clean(&blob[*pos], len)) {
        return ERR_MALFORMED_PACKET;
    }
    *out = &blob[*pos];
    *pos += len + 1u;
    return ERR_OK;
}

static ErrCode i18n_read_messages(const char *text, size_t text_len, const JsonToken *t, int32_t messages,
                                  I18nCatalog *cat) {
    uint32_t members = t[messages].size;
    if (t[messages].type != JSON_OBJECT || members > I18N_MAX_ENTRIES) {
        return ERR_MALFORMED_PACKET;
    }
    // Decoded strings are never longer than their escaped source.
    cat->strings = malloc(text_len + 1u);
    cat->entries = calloc((members > 0) ? members : 1u, sizeof(*cat->entries));
    if (cat->strings == NULL || cat->entries == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t pos = 0;
    uint32_t at = (uint32_t)messages + 1u;
    for (uint32_t i = 0; i < members; i++) {
        I18nEntry *e = &cat->entries[cat->count];
        uint32_t value_at = at + 1u;
        ErrCode err = i18n_take_string(text, &t[at], cat->strings, text_len + 1u, &pos, &e->key);
        if (err == ERR_OK) {
            err = i18n_take_string(text, &t[value_at], cat->strings, text_len + 1u, &pos, &e->value);
        }
        if (err != ERR_OK || !i18n_formats_match(e->key, e->value)) {
            return ERR_MALFORMED_PACKET;
        }
        cat->count++;
        at = t[value_at].next;
    }
    qsort(cat->entries, cat->count, sizeof(*cat->entries), i18n_entry_cmp);
    return ERR_OK;
}

ErrCode i18n_catalog_parse(StrSlice json, I18nCatalog **out_catalog) {
    if (json.ptr == NULL || out_catalog == NULL) {
        return ERR_INVALID_ARG;
    }
    if (json.len == 0 || json.len > I18N_MAX_FILE_BYTES) {
        return ERR_TOO_LARGE;
    }
    JsonToken *tokens = calloc(I18N_MAX_TOKENS, sizeof(*tokens));
    I18nCatalog *cat = calloc(1, sizeof(*cat));
    size_t count = 0;
    ErrCode err = (tokens != NULL && cat != NULL) ? ERR_OK : ERR_OUT_OF_MEMORY;
    if (err == ERR_OK) {
        err = json_parse(json.ptr, json.len, tokens, I18N_MAX_TOKENS, &count);
    }
    if (err == ERR_OK && (count == 0 || tokens[0].type != JSON_OBJECT)) {
        err = ERR_MALFORMED_PACKET;
    }
    int32_t meta = (err == ERR_OK) ? json_object_find(json.ptr, tokens, count, 0, "_meta") : -1;
    int32_t messages = (err == ERR_OK) ? json_object_find(json.ptr, tokens, count, 0, "messages") : -1;
    if (err == ERR_OK && (meta < 0 || messages < 0 || tokens[meta].type != JSON_OBJECT)) {
        err = ERR_MALFORMED_PACKET;
    }
    if (err == ERR_OK) {
        err = i18n_read_meta(json.ptr, tokens, count, meta, cat);
    }
    if (err == ERR_OK) {
        err = i18n_read_messages(json.ptr, json.len, tokens, messages, cat);
    }
    free(tokens);
    tokens = NULL;
    if (err != ERR_OK) {
        i18n_catalog_destroy(&cat);
        return err;
    }
    *out_catalog = cat;
    return ERR_OK;
}

void i18n_catalog_destroy(I18nCatalog **catalog) {
    if (catalog == NULL || *catalog == NULL) {
        return;
    }
    free((*catalog)->entries);
    free((*catalog)->strings);
    free(*catalog);
    *catalog = NULL;
}

const char *i18n_catalog_lookup(const I18nCatalog *catalog, const char *msgid) {
    if (catalog == NULL || msgid == NULL || catalog->count == 0) {
        return NULL;
    }
    I18nEntry probe = {.key = msgid, .value = NULL};
    const I18nEntry *hit = bsearch(&probe, catalog->entries, catalog->count, sizeof(probe), i18n_entry_cmp);
    return (hit != NULL) ? hit->value : NULL;
}

size_t i18n_catalog_count(const I18nCatalog *catalog) {
    return (catalog != NULL) ? catalog->count : 0;
}

const char *i18n_catalog_language(const I18nCatalog *catalog) {
    return (catalog != NULL) ? catalog->language : "en";
}

const char *i18n_catalog_name(const I18nCatalog *catalog) {
    return (catalog != NULL && catalog->name[0] != '\0') ? catalog->name : i18n_catalog_language(catalog);
}

bool i18n_catalog_is_rtl(const I18nCatalog *catalog) {
    return catalog != NULL && catalog->is_rtl;
}

// ---------------------------------------------------------------------------
// Active catalog (main thread)
// ---------------------------------------------------------------------------

static I18nCatalog *g_active;

void i18n_set_active(I18nCatalog *catalog) {
    i18n_catalog_destroy(&g_active);
    g_active = catalog;
}

const char *i18n_tr(const char *msgid) {
    const char *value = i18n_catalog_lookup(g_active, msgid);
    return (value != NULL) ? value : msgid;
}

bool i18n_active_is_rtl(void) {
    return i18n_catalog_is_rtl(g_active);
}

const char *i18n_active_language(void) {
    return i18n_catalog_language(g_active);
}
