#include "core/card.h"

#include <stdio.h>
#include <string.h>

#include "core/json.h"

static const char *const CARD_STATUS_NAMES[] = {"neutral", "info", "success", "warning", "danger"};
static const char *const CARD_ACTION_NAMES[] = {"button", "select", "link"};

#define CARD_STATUS_COUNT (sizeof(CARD_STATUS_NAMES) / sizeof(CARD_STATUS_NAMES[0]))
#define CARD_ACTION_KIND_COUNT (sizeof(CARD_ACTION_NAMES) / sizeof(CARD_ACTION_NAMES[0]))

typedef struct {
    const char *text;
    const JsonToken *tokens;
    size_t count;
} CardDoc;

typedef struct {
    char *out;
    size_t cap;
    size_t len;
    bool has_overflowed;
} CardWriter;

static bool card_starts_with(StrSlice s, const char *prefix) {
    size_t n = strlen(prefix);
    return s.len > n && memcmp(s.ptr, prefix, n) == 0;
}

bool card_url_is_valid(StrSlice url) {
    if (url.ptr == NULL || url.len > CARD_MAX_URL_BYTES ||
        !(card_starts_with(url, "https://") || card_starts_with(url, "http://"))) {
        return false;
    }
    for (size_t i = 0; i < url.len; i++) {
        unsigned char c = (unsigned char)url.ptr[i];
        if (c <= 0x20u || c >= 0x7Fu || c == '"' || c == '<' || c == '>' || c == '\\') {
            return false;
        }
    }
    return true;
}

bool card_split_body(StrSlice body, StrSlice *out_fallback, StrSlice *out_json) {
    const size_t marker_len = sizeof(CARD_MARKER) - 1u;
    if (body.ptr == NULL || out_fallback == NULL || out_json == NULL) {
        return false;
    }
    for (size_t i = 0; i + marker_len <= body.len; i++) {
        if (body.ptr[i] == '\n' && memcmp(body.ptr + i, CARD_MARKER, marker_len) == 0) {
            *out_fallback = str_make(body.ptr, i);
            *out_json = str_make(body.ptr + i + marker_len, body.len - i - marker_len);
            return true;
        }
    }
    return false;
}

static ErrCode card_read_text(const CardDoc *doc, int32_t object, const char *key, char *out, size_t cap) {
    int32_t at = json_object_find(doc->text, doc->tokens, doc->count, object, key);
    if (at < 0) {
        return ERR_OK;
    }
    ErrCode err = json_string_decode(doc->text, &doc->tokens[at], out, cap, NULL);
    return (err == ERR_INVALID_ARG) ? ERR_MALFORMED_PACKET : err;
}

static ErrCode card_read_enum(const CardDoc *doc, int32_t object, const char *key, const char *const *names,
                              size_t name_count, uint32_t *out) {
    int32_t at = json_object_find(doc->text, doc->tokens, doc->count, object, key);
    if (at < 0) {
        return ERR_OK;
    }
    for (size_t i = 0; i < name_count; i++) {
        if (json_string_equals(doc->text, &doc->tokens[at], names[i])) {
            *out = (uint32_t)i;
            return ERR_OK;
        }
    }
    return ERR_MALFORMED_PACKET;
}

static ErrCode card_read_array(const CardDoc *doc, int32_t object, const char *key, uint32_t max, int32_t *out_array,
                               uint32_t *out_count) {
    *out_count = 0;
    *out_array = json_object_find(doc->text, doc->tokens, doc->count, object, key);
    if (*out_array < 0) {
        return ERR_OK;
    }
    const JsonToken *array = &doc->tokens[*out_array];
    if (array->type != JSON_ARRAY) {
        return ERR_MALFORMED_PACKET;
    }
    if (array->size > max) {
        return ERR_TOO_LARGE;
    }
    *out_count = array->size;
    return ERR_OK;
}

static ErrCode card_read_fields(const CardDoc *doc, Card *card) {
    int32_t array = -1;
    ErrCode err = card_read_array(doc, 0, "fields", CARD_MAX_FIELDS, &array, &card->field_count);
    for (uint32_t i = 0; err == ERR_OK && i < card->field_count; i++) {
        int32_t item = json_array_at(doc->tokens, doc->count, array, i);
        err = card_read_text(doc, item, "name", card->fields[i].name, sizeof(card->fields[i].name));
        if (err == ERR_OK) {
            err = card_read_text(doc, item, "value", card->fields[i].value, sizeof(card->fields[i].value));
        }
    }
    return err;
}

static ErrCode card_read_options(const CardDoc *doc, int32_t item, CardAction *action) {
    int32_t array = -1;
    ErrCode err = card_read_array(doc, item, "options", CARD_MAX_OPTIONS, &array, &action->option_count);
    for (uint32_t i = 0; err == ERR_OK && i < action->option_count; i++) {
        int32_t option = json_array_at(doc->tokens, doc->count, array, i);
        CardOption *o = &action->options[i];
        err = card_read_text(doc, option, "label", o->label, sizeof(o->label));
        if (err == ERR_OK) {
            err = card_read_text(doc, option, "value", o->value, sizeof(o->value));
        }
    }
    return err;
}

static ErrCode card_read_action(const CardDoc *doc, int32_t item, CardAction *action) {
    uint32_t kind = (uint32_t)CARD_ACTION_BUTTON;
    ErrCode err = card_read_enum(doc, item, "type", CARD_ACTION_NAMES, CARD_ACTION_KIND_COUNT, &kind);
    action->kind = (CardActionKind)kind;
    if (err == ERR_OK) {
        err = card_read_text(doc, item, "id", action->id, sizeof(action->id));
    }
    if (err == ERR_OK) {
        err = card_read_text(doc, item, "label", action->label, sizeof(action->label));
    }
    if (err == ERR_OK) {
        err = card_read_text(doc, item, "value", action->value, sizeof(action->value));
    }
    if (err == ERR_OK) {
        err = card_read_text(doc, item, "url", action->url, sizeof(action->url));
    }
    return (err == ERR_OK) ? card_read_options(doc, item, action) : err;
}

static ErrCode card_read_actions(const CardDoc *doc, Card *card) {
    int32_t array = -1;
    ErrCode err = card_read_array(doc, 0, "actions", CARD_MAX_ACTIONS, &array, &card->action_count);
    for (uint32_t i = 0; err == ERR_OK && i < card->action_count; i++) {
        err = card_read_action(doc, json_array_at(doc->tokens, doc->count, array, i), &card->actions[i]);
    }
    return err;
}

static ErrCode card_read_head(const CardDoc *doc, Card *card) {
    uint32_t status = 0;
    ErrCode err = card_read_enum(doc, 0, "status", CARD_STATUS_NAMES, CARD_STATUS_COUNT, &status);
    card->status = (CardStatus)status;
    if (err == ERR_OK) {
        err = card_read_text(doc, 0, "title", card->title, sizeof(card->title));
    }
    if (err == ERR_OK) {
        err = card_read_text(doc, 0, "url", card->url, sizeof(card->url));
    }
    return (err == ERR_OK) ? card_read_text(doc, 0, "text", card->text, sizeof(card->text)) : err;
}

ErrCode card_parse(StrSlice json, Card *out) {
    if (json.ptr == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    if (json.len > CARD_MAX_JSON_BYTES) {
        return ERR_TOO_LARGE;
    }
    memset(out, 0, sizeof(*out));
    JsonToken tokens[CARD_MAX_TOKENS];
    CardDoc doc = {.text = json.ptr, .tokens = tokens};
    ErrCode err = json_parse(json.ptr, json.len, tokens, CARD_MAX_TOKENS, &doc.count);
    if (err == ERR_OK && tokens[0].type != JSON_OBJECT) {
        err = ERR_MALFORMED_PACKET;
    }
    if (err == ERR_OK) {
        err = card_read_head(&doc, out);
    }
    if (err == ERR_OK) {
        err = card_read_fields(&doc, out);
    }
    if (err == ERR_OK) {
        err = card_read_actions(&doc, out);
    }
    return (err == ERR_OK) ? card_validate(out) : err;
}

static bool card_line_is_valid(const char *text, bool is_required) {
    StrSlice s = str_from_cstr(text);
    return (s.len > 0 || !is_required) && utf8_is_valid(s.ptr, s.len) && !str_has_control_chars(s, false);
}

static bool card_id_is_valid(const char *id) {
    size_t len = strlen(id);
    for (size_t i = 0; i < len; i++) {
        char c = id[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                     c == '-' || c == '.' || c == ':';
        if (!is_ok) {
            return false;
        }
    }
    return len > 0;
}

static bool card_action_is_valid(const CardAction *a) {
    if (!card_line_is_valid(a->label, true) || a->option_count > CARD_MAX_OPTIONS) {
        return false;
    }
    if (a->kind == CARD_ACTION_LINK) {
        return card_url_is_valid(str_from_cstr(a->url)) && a->option_count == 0;
    }
    if (!card_id_is_valid(a->id) || !card_line_is_valid(a->value, false) || a->url[0] != '\0') {
        return false;
    }
    if (a->kind == CARD_ACTION_BUTTON) {
        return a->option_count == 0;
    }
    for (uint32_t i = 0; i < a->option_count; i++) {
        if (!card_line_is_valid(a->options[i].label, true) || !card_line_is_valid(a->options[i].value, true)) {
            return false;
        }
    }
    return a->kind == CARD_ACTION_SELECT && a->option_count > 0;
}

ErrCode card_validate(const Card *card) {
    if (card == NULL || (size_t)card->status >= CARD_STATUS_COUNT || card->field_count > CARD_MAX_FIELDS ||
        card->action_count > CARD_MAX_ACTIONS) {
        return ERR_INVALID_ARG;
    }
    StrSlice text = str_from_cstr(card->text);
    if (!card_line_is_valid(card->title, false) || !utf8_is_valid(text.ptr, text.len) ||
        str_has_control_chars(text, true) ||
        (card->url[0] != '\0' && !card_url_is_valid(str_from_cstr(card->url)))) {
        return ERR_MALFORMED_PACKET;
    }
    if (card->title[0] == '\0' && text.len == 0 && card->field_count == 0) {
        return ERR_MALFORMED_PACKET;
    }
    for (uint32_t i = 0; i < card->field_count; i++) {
        if (!card_line_is_valid(card->fields[i].name, true) || !card_line_is_valid(card->fields[i].value, false)) {
            return ERR_MALFORMED_PACKET;
        }
    }
    for (uint32_t i = 0; i < card->action_count; i++) {
        if (!card_action_is_valid(&card->actions[i])) {
            return ERR_MALFORMED_PACKET;
        }
    }
    return ERR_OK;
}

static void card_put(CardWriter *w, const char *bytes, size_t len) {
    if (w->has_overflowed || len >= w->cap - w->len) {
        w->has_overflowed = true;
        return;
    }
    memcpy(w->out + w->len, bytes, len);
    w->len += len;
    w->out[w->len] = '\0';
}

static void card_put_cstr(CardWriter *w, const char *text) {
    card_put(w, text, strlen(text));
}

static void card_put_string(CardWriter *w, const char *text) {
    card_put_cstr(w, "\"");
    for (const char *c = text; *c != '\0'; c++) {
        if (*c == '"' || *c == '\\') {
            char escaped[2] = {'\\', *c};
            card_put(w, escaped, sizeof(escaped));
        } else if (*c == '\n') {
            card_put_cstr(w, "\\n");
        } else if (*c == '\t') {
            card_put_cstr(w, "\\t");
        } else {
            card_put(w, c, 1u);
        }
    }
    card_put_cstr(w, "\"");
}

static void card_put_pair(CardWriter *w, const char *key, const char *value, bool *is_first) {
    if (value[0] == '\0') {
        return;
    }
    card_put_cstr(w, *is_first ? "" : ",");
    *is_first = false;
    card_put_string(w, key);
    card_put_cstr(w, ":");
    card_put_string(w, value);
}

static void card_put_action(CardWriter *w, const CardAction *a) {
    bool is_first = true;
    card_put_cstr(w, "{");
    card_put_pair(w, "type", CARD_ACTION_NAMES[a->kind], &is_first);
    card_put_pair(w, "id", a->id, &is_first);
    card_put_pair(w, "label", a->label, &is_first);
    card_put_pair(w, "value", a->value, &is_first);
    card_put_pair(w, "url", a->url, &is_first);
    if (a->option_count > 0) {
        card_put_cstr(w, ",\"options\":[");
        for (uint32_t i = 0; i < a->option_count; i++) {
            bool is_first_key = true;
            card_put_cstr(w, (i > 0) ? ",{" : "{");
            card_put_pair(w, "label", a->options[i].label, &is_first_key);
            card_put_pair(w, "value", a->options[i].value, &is_first_key);
            card_put_cstr(w, "}");
        }
        card_put_cstr(w, "]");
    }
    card_put_cstr(w, "}");
}

static void card_put_fields(CardWriter *w, const Card *card) {
    if (card->field_count == 0) {
        return;
    }
    card_put_cstr(w, ",\"fields\":[");
    for (uint32_t i = 0; i < card->field_count; i++) {
        bool is_first = true;
        card_put_cstr(w, (i > 0) ? ",{" : "{");
        card_put_pair(w, "name", card->fields[i].name, &is_first);
        card_put_pair(w, "value", card->fields[i].value, &is_first);
        card_put_cstr(w, "}");
    }
    card_put_cstr(w, "]");
}

ErrCode card_encode(const Card *card, char *out, size_t cap, size_t *out_len) {
    if (out == NULL || out_len == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = card_validate(card);
    if (err != ERR_OK) {
        return err;
    }
    CardWriter w = {.out = out, .cap = cap};
    bool is_first = true;
    card_put_cstr(&w, "{");
    card_put_pair(&w, "status", CARD_STATUS_NAMES[card->status], &is_first);
    card_put_pair(&w, "title", card->title, &is_first);
    card_put_pair(&w, "url", card->url, &is_first);
    card_put_pair(&w, "text", card->text, &is_first);
    card_put_fields(&w, card);
    if (card->action_count > 0) {
        card_put_cstr(&w, ",\"actions\":[");
        for (uint32_t i = 0; i < card->action_count; i++) {
            card_put_cstr(&w, (i > 0) ? "," : "");
            card_put_action(&w, &card->actions[i]);
        }
        card_put_cstr(&w, "]");
    }
    card_put_cstr(&w, "}");
    if (w.has_overflowed || w.len > CARD_MAX_JSON_BYTES) {
        return ERR_TOO_LARGE;
    }
    *out_len = w.len;
    return ERR_OK;
}

ErrCode card_make_body(StrSlice fallback, const Card *card, char *out, size_t cap, size_t *out_len) {
    const size_t marker_len = sizeof(CARD_MARKER) - 1u;
    if (card == NULL || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    StrSlice head = (fallback.len > 0) ? fallback : str_from_cstr(card->title);
    if (head.len == 0) {
        head = str_from_cstr((card->text[0] != '\0') ? card->text : card->fields[0].name);
    }
    if (head.len >= cap || marker_len >= cap - head.len) {
        return ERR_TOO_LARGE;
    }
    size_t json_len = 0;
    ErrCode err = card_encode(card, out + head.len + marker_len, cap - head.len - marker_len, &json_len);
    if (err != ERR_OK) {
        return err;
    }
    memcpy(out, head.ptr, head.len);
    memcpy(out + head.len, CARD_MARKER, marker_len);
    *out_len = head.len + marker_len + json_len;
    return ERR_OK;
}

ErrCode card_normalize_body(StrSlice body, char *out, size_t cap, size_t *out_len) {
    StrSlice fallback = {0};
    StrSlice json = {0};
    if (!card_split_body(body, &fallback, &json)) {
        return ERR_NOT_FOUND;
    }
    Card card;
    ErrCode err = card_parse(json, &card);
    return (err == ERR_OK) ? card_make_body(fallback, &card, out, cap, out_len) : err;
}

bool card_resolve_action(const Card *card, uint32_t action_index, uint32_t option_index, StrSlice *out_id,
                         StrSlice *out_value) {
    if (card == NULL || action_index >= card->action_count) {
        return false;
    }
    const CardAction *a = &card->actions[action_index];
    if (a->kind == CARD_ACTION_LINK || (a->kind == CARD_ACTION_SELECT && option_index >= a->option_count)) {
        return false;
    }
    *out_id = str_from_cstr(a->id);
    *out_value = str_from_cstr((a->kind == CARD_ACTION_SELECT) ? a->options[option_index].value : a->value);
    return true;
}

StrSlice card_visible_text(StrSlice body) {
    StrSlice fallback = {0};
    StrSlice json = {0};
    return card_split_body(body, &fallback, &json) ? fallback : body;
}
