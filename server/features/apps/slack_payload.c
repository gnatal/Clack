#include "features/apps/slack_payload.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/card.h"
#include "core/json.h"

#define SLACK_MAX_ATTACHMENTS 5u
#define SLACK_MAX_BLOCKS      50u
#define SLACK_MAX_ELEMENTS    25u

typedef struct {
    const char *json;
    size_t count;
    JsonToken tokens[SLACK_MAX_TOKENS];
    char raw[SLACK_MAX_PAYLOAD_BYTES + 1u];
    char clean[SLACK_MAX_PAYLOAD_BYTES + 1u];
    char message[CARD_MAX_TEXT_BYTES * 3u + 1u];
    char fallback[CARD_MAX_TEXT_BYTES + 1u];
    Card card;
    bool has_card;
} SlackDoc;

static int32_t slack_find(const SlackDoc *d, int32_t object, const char *key) {
    return json_object_find(d->json, d->tokens, d->count, object, key);
}

static int32_t slack_at(const SlackDoc *d, int32_t array, uint32_t i) {
    return json_array_at(d->tokens, d->count, array, i);
}

static size_t slack_entity(const char *s, size_t len, char *out) {
    static const struct {
        const char *text;
        char value;
    } map[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}};
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        size_t n = strlen(map[i].text);
        if (len >= n && memcmp(s, map[i].text, n) == 0) {
            *out = map[i].value;
            return n;
        }
    }
    return 0;
}

static size_t slack_put(char *out, size_t cap, size_t at, const char *s, size_t len) {
    size_t room = cap - at;
    size_t n = (len < room) ? len : room;
    memcpy(out + at, s, n);
    return at + n;
}

static size_t slack_link(const char *s, size_t len, char *out, size_t cap, size_t *at) {
    size_t end = 1;
    size_t bar = 0;
    while (end < len && s[end] != '>' && s[end] != '<' && s[end] != '\n') {
        bar = (s[end] == '|' && bar == 0) ? end : bar;
        end++;
    }
    if (end >= len || s[end] != '>' || end == 1u) {
        return 0;
    }
    if (bar == 0) {
        *at = slack_put(out, cap, *at, s + 1, end - 1u);
        return end + 1u;
    }
    *at = slack_put(out, cap, *at, s + bar + 1u, end - bar - 1u);
    *at = slack_put(out, cap, *at, " (", 2);
    *at = slack_put(out, cap, *at, s + 1, bar - 1u);
    *at = slack_put(out, cap, *at, ")", 1);
    return end + 1u;
}

static StrSlice slack_clean(SlackDoc *d, size_t len, bool is_line) {
    size_t n = 0;
    size_t i = 0;
    const size_t cap = sizeof(d->clean) - 1u;
    while (i < len && n < cap) {
        char ch = d->raw[i];
        char entity = '\0';
        size_t used = (ch == '&') ? slack_entity(d->raw + i, len - i, &entity) : 0u;
        if (used > 0) {
            d->clean[n++] = entity;
        } else if (ch == '<') {
            used = slack_link(d->raw + i, len - i, d->clean, cap, &n);
        }
        if (used > 0) {
            i += used;
            continue;
        }
        bool is_break = ch == '\n' || ch == '\t';
        bool is_control = ((unsigned char)ch < 0x20u || ch == 0x7F) && !is_break;
        if (!is_control) {
            d->clean[n++] = (is_break && is_line) ? ' ' : ch;
        }
        i++;
    }
    while (n > 0 && (d->clean[n - 1u] == ' ' || d->clean[n - 1u] == '\n')) {
        n--;
    }
    return str_make(d->clean, n);
}

static StrSlice slack_string(SlackDoc *d, int32_t object, const char *key, bool is_line) {
    int32_t at = slack_find(d, object, key);
    size_t len = 0;
    if (at < 0 || d->tokens[at].type != JSON_STRING ||
        json_string_decode(d->json, &d->tokens[at], d->raw, sizeof(d->raw), &len) != ERR_OK) {
        return str_make("", 0);
    }
    return slack_clean(d, len, is_line);
}

static void slack_append(char *out, size_t cap, StrSlice text) {
    size_t at = strlen(out);
    if (text.len == 0 || at + 2u >= cap) {
        return;
    }
    if (at > 0) {
        out[at++] = '\n';
        out[at] = '\0';
    }
    str_copy_truncated(out + at, cap - at, text);
}

static void slack_set_once(char *out, size_t cap, StrSlice text) {
    if (out[0] == '\0' && text.len > 0) {
        str_copy_truncated(out, cap, text);
    }
}

static int slack_hex_pair(const char *s) {
    int value = 0;
    for (int i = 0; i < 2; i++) {
        char c = s[i];
        int digit = -1;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            digit = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            digit = c - 'A' + 10;
        }
        if (digit < 0) {
            return -1;
        }
        value = value * 16 + digit;
    }
    return value;
}

static CardStatus slack_status(StrSlice color) {
    if (str_equals(color, str_from_cstr("good"))) {
        return CARD_STATUS_SUCCESS;
    }
    if (str_equals(color, str_from_cstr("warning"))) {
        return CARD_STATUS_WARNING;
    }
    if (str_equals(color, str_from_cstr("danger"))) {
        return CARD_STATUS_DANGER;
    }
    if (color.len != 7u || color.ptr[0] != '#') {
        return CARD_STATUS_NEUTRAL;
    }
    int r = slack_hex_pair(color.ptr + 1);
    int g = slack_hex_pair(color.ptr + 3);
    int b = slack_hex_pair(color.ptr + 5);
    if (r < 0 || g < 0 || b < 0) {
        return CARD_STATUS_NEUTRAL;
    }
    if (r > 150 && g > 110 && b < 110) {
        return CARD_STATUS_WARNING;
    }
    if (r > g + 40 && r > b + 40) {
        return CARD_STATUS_DANGER;
    }
    if (g > r + 40 && g >= b) {
        return CARD_STATUS_SUCCESS;
    }
    return (b > r + 40) ? CARD_STATUS_INFO : CARD_STATUS_NEUTRAL;
}

static void slack_add_field(Card *card, StrSlice name, StrSlice value) {
    if (card->field_count >= CARD_MAX_FIELDS || name.len == 0) {
        return;
    }
    CardField *f = &card->fields[card->field_count++];
    str_copy_truncated(f->name, sizeof(f->name), name);
    str_copy_truncated(f->value, sizeof(f->value), value);
}

static void slack_add_attachment_field(SlackDoc *d, int32_t field) {
    if (d->card.field_count >= CARD_MAX_FIELDS) {
        return;
    }
    char name[CARD_MAX_FIELD_NAME_BYTES + 1];
    str_copy_truncated(name, sizeof(name), slack_string(d, field, "title", true));
    StrSlice value = slack_string(d, field, "value", true);
    slack_add_field(&d->card, str_from_cstr((name[0] != '\0') ? name : "-"), value);
}

static void slack_set_url(SlackDoc *d, StrSlice url) {
    if (d->card.url[0] == '\0' && card_url_is_valid(url)) {
        str_copy_truncated(d->card.url, sizeof(d->card.url), url);
    }
}

static uint32_t slack_array_size(const SlackDoc *d, int32_t array, uint32_t max) {
    if (array < 0 || d->tokens[array].type != JSON_ARRAY) {
        return 0;
    }
    return (d->tokens[array].size < max) ? d->tokens[array].size : max;
}

static void slack_read_attachment(SlackDoc *d, int32_t at) {
    if (d->card.status == CARD_STATUS_NEUTRAL) {
        d->card.status = slack_status(slack_string(d, at, "color", true));
    }
    bool is_first_title = d->card.title[0] == '\0';
    StrSlice title = slack_string(d, at, "title", true);
    if (is_first_title) {
        str_copy_truncated(d->card.title, sizeof(d->card.title), title);
    } else {
        slack_append(d->card.text, sizeof(d->card.text), title);
    }
    slack_set_url(d, slack_string(d, at, "title_link", true));
    slack_append(d->card.text, sizeof(d->card.text), slack_string(d, at, "pretext", false));
    slack_append(d->card.text, sizeof(d->card.text), slack_string(d, at, "text", false));
    slack_set_once(d->fallback, sizeof(d->fallback), slack_string(d, at, "fallback", true));
    int32_t fields = slack_find(d, at, "fields");
    uint32_t count = slack_array_size(d, fields, CARD_MAX_FIELDS);
    for (uint32_t i = 0; i < count; i++) {
        slack_add_attachment_field(d, slack_at(d, fields, i));
    }
}

static void slack_read_section_field(SlackDoc *d, int32_t field) {
    StrSlice text = slack_string(d, field, "text", false);
    size_t cut = 0;
    while (cut < text.len && text.ptr[cut] != '\n') {
        cut++;
    }
    StrSlice name = str_make(text.ptr, cut);
    while (name.len > 0 && (name.ptr[0] == '*' || name.ptr[0] == ' ')) {
        name = str_make(name.ptr + 1, name.len - 1u);
    }
    while (name.len > 0 && strchr("*: ", name.ptr[name.len - 1u]) != NULL) {
        name.len--;
    }
    if (cut >= text.len) {
        slack_append(d->card.text, sizeof(d->card.text), text);
        return;
    }
    char value[CARD_MAX_FIELD_VALUE_BYTES + 1];
    str_copy_truncated(value, sizeof(value), str_make(text.ptr + cut + 1u, text.len - cut - 1u));
    for (char *c = value; *c != '\0'; c++) {
        *c = (*c == '\n' || *c == '\t') ? ' ' : *c;
    }
    slack_add_field(&d->card, name, str_from_cstr(value));
}

static void slack_copy_id(char *out, size_t cap, StrSlice id) {
    size_t n = 0;
    for (size_t i = 0; i < id.len && n + 1u < cap; i++) {
        char c = id.ptr[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                     c == '-' || c == '.' || c == ':';
        out[n++] = is_ok ? c : '_';
    }
    out[n] = '\0';
}

static void slack_read_options(SlackDoc *d, int32_t element, CardAction *a) {
    int32_t options = slack_find(d, element, "options");
    uint32_t count = slack_array_size(d, options, CARD_MAX_OPTIONS);
    for (uint32_t i = 0; i < count; i++) {
        int32_t option = slack_at(d, options, i);
        CardOption *o = &a->options[a->option_count];
        str_copy_truncated(o->label, sizeof(o->label), slack_string(d, slack_find(d, option, "text"), "text", true));
        str_copy_truncated(o->value, sizeof(o->value), slack_string(d, option, "value", true));
        if (o->label[0] != '\0' && o->value[0] != '\0') {
            a->option_count++;
        }
    }
}

static void slack_read_element(SlackDoc *d, int32_t element) {
    if (d->card.action_count >= CARD_MAX_ACTIONS) {
        return;
    }
    CardAction *a = &d->card.actions[d->card.action_count];
    memset(a, 0, sizeof(*a));
    StrSlice type = slack_string(d, element, "type", true);
    bool is_button = str_equals(type, str_from_cstr("button"));
    bool is_select = str_equals(type, str_from_cstr("static_select"));
    const char *label_key = is_button ? "text" : "placeholder";
    str_copy_truncated(a->label, sizeof(a->label), slack_string(d, slack_find(d, element, label_key), "text", true));
    StrSlice url = slack_string(d, element, "url", true);
    if (is_button && card_url_is_valid(url)) {
        a->kind = CARD_ACTION_LINK;
        str_copy_truncated(a->url, sizeof(a->url), url);
    } else {
        a->kind = is_select ? CARD_ACTION_SELECT : CARD_ACTION_BUTTON;
        slack_copy_id(a->id, sizeof(a->id), slack_string(d, element, "action_id", true));
        str_copy_truncated(a->value, sizeof(a->value), slack_string(d, element, "value", true));
        slack_read_options(d, element, a);
    }
    bool is_usable = a->label[0] != '\0' && (a->kind == CARD_ACTION_LINK || a->id[0] != '\0') &&
                     (a->kind != CARD_ACTION_SELECT || a->option_count > 0);
    if ((is_button || is_select) && is_usable) {
        d->card.action_count++;
    }
}

static void slack_read_block(SlackDoc *d, int32_t block) {
    int32_t text_object = slack_find(d, block, "text");
    StrSlice type = slack_string(d, block, "type", true);
    if (str_equals(type, str_from_cstr("header"))) {
        StrSlice header = slack_string(d, text_object, "text", true);
        if (d->card.title[0] == '\0') {
            str_copy_truncated(d->card.title, sizeof(d->card.title), header);
        } else {
            slack_append(d->card.text, sizeof(d->card.text), header);
        }
        return;
    }
    if (str_equals(type, str_from_cstr("section"))) {
        slack_append(d->card.text, sizeof(d->card.text), slack_string(d, text_object, "text", false));
        int32_t fields = slack_find(d, block, "fields");
        uint32_t count = slack_array_size(d, fields, CARD_MAX_FIELDS);
        for (uint32_t i = 0; i < count; i++) {
            slack_read_section_field(d, slack_at(d, fields, i));
        }
        return;
    }
    bool is_context = str_equals(type, str_from_cstr("context"));
    if (!is_context && !str_equals(type, str_from_cstr("actions"))) {
        return;
    }
    int32_t elements = slack_find(d, block, "elements");
    uint32_t count = slack_array_size(d, elements, SLACK_MAX_ELEMENTS);
    for (uint32_t i = 0; i < count; i++) {
        int32_t element = slack_at(d, elements, i);
        if (is_context) {
            slack_append(d->card.text, sizeof(d->card.text), slack_string(d, element, "text", false));
        } else {
            slack_read_element(d, element);
        }
    }
}

static ErrCode slack_read_parts(SlackDoc *d) {
    int32_t native = slack_find(d, 0, "card");
    if (native >= 0) {
        const JsonToken *t = &d->tokens[native];
        d->has_card = true;
        return (t->type == JSON_OBJECT) ? card_parse(str_make(d->json + t->start, t->end - t->start), &d->card)
                                        : ERR_MALFORMED_PACKET;
    }
    int32_t blocks = slack_find(d, 0, "blocks");
    uint32_t block_count = slack_array_size(d, blocks, SLACK_MAX_BLOCKS);
    for (uint32_t i = 0; i < block_count; i++) {
        slack_read_block(d, slack_at(d, blocks, i));
    }
    bool has_blocks = card_validate(&d->card) == ERR_OK;
    int32_t attachments = slack_find(d, 0, "attachments");
    uint32_t attachment_count = slack_array_size(d, attachments, SLACK_MAX_ATTACHMENTS);
    for (uint32_t i = 0; i < attachment_count; i++) {
        int32_t at = slack_at(d, attachments, i);
        slack_read_attachment(d, at);
        int32_t nested = slack_find(d, at, "blocks");
        uint32_t nested_count = slack_array_size(d, nested, SLACK_MAX_BLOCKS);
        for (uint32_t k = 0; k < nested_count; k++) {
            slack_read_block(d, slack_at(d, nested, k));
        }
    }
    if (has_blocks) {
        str_copy_truncated(d->fallback, sizeof(d->fallback), str_from_cstr(d->card.title));
        d->message[0] = (d->fallback[0] != '\0') ? '\0' : d->message[0];
    }
    d->has_card = (block_count > 0 || attachment_count > 0) && card_validate(&d->card) == ERR_OK;
    return ERR_OK;
}

static ErrCode slack_write_body(const SlackDoc *d, char *out, size_t cap, size_t *out_len) {
    StrSlice text = str_from_cstr((d->message[0] != '\0') ? d->message : d->fallback);
    if (d->has_card) {
        return card_make_body(str_make(text.ptr, utf8_floor_boundary(text.ptr, text.len, CARD_MAX_TEXT_BYTES)),
                              &d->card, out, cap, out_len);
    }
    if (text.len == 0) {
        return ERR_MALFORMED_PACKET;
    }
    if (text.len >= cap) {
        return ERR_TOO_LARGE;
    }
    memcpy(out, text.ptr, text.len);
    *out_len = text.len;
    return ERR_OK;
}

ErrCode slack_payload_to_body(StrSlice json, char *out, size_t cap, size_t *out_len) {
    if (json.ptr == NULL || out == NULL || out_len == NULL || cap == 0) {
        return ERR_INVALID_ARG;
    }
    if (json.len > SLACK_MAX_PAYLOAD_BYTES) {
        return ERR_TOO_LARGE;
    }
    SlackDoc *d = calloc(1, sizeof(*d));
    if (d == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    d->json = json.ptr;
    ErrCode err = json_parse(json.ptr, json.len, d->tokens, SLACK_MAX_TOKENS, &d->count);
    if (err == ERR_OK && d->tokens[0].type != JSON_OBJECT) {
        err = ERR_MALFORMED_PACKET;
    }
    if (err == ERR_OK) {
        str_copy_truncated(d->message, sizeof(d->message), slack_string(d, 0, "text", false));
        err = slack_read_parts(d);
    }
    if (err == ERR_OK) {
        err = slack_write_body(d, out, cap, out_len);
    }
    free(d);
    d = NULL;
    return err;
}
