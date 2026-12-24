#ifndef CLACK_CORE_CARD_H
#define CLACK_CORE_CARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define CARD_MARKER              "\n[clack-card:v1]"
#define CARD_MAX_JSON_BYTES      6144u
#define CARD_MAX_TOKENS          320u
#define CARD_MAX_TITLE_BYTES     160u
#define CARD_MAX_TEXT_BYTES      2000u
#define CARD_MAX_URL_BYTES       500u
#define CARD_MAX_FIELDS          10u
#define CARD_MAX_FIELD_NAME_BYTES  60u
#define CARD_MAX_FIELD_VALUE_BYTES 200u
#define CARD_MAX_ACTIONS         5u
#define CARD_MAX_ACTION_ID_BYTES 32u
#define CARD_MAX_LABEL_BYTES     48u
#define CARD_MAX_VALUE_BYTES     128u
#define CARD_MAX_OPTIONS         10u

typedef enum {
    CARD_STATUS_NEUTRAL,
    CARD_STATUS_INFO,
    CARD_STATUS_SUCCESS,
    CARD_STATUS_WARNING,
    CARD_STATUS_DANGER,
} CardStatus;

typedef enum {
    CARD_ACTION_BUTTON,
    CARD_ACTION_SELECT,
    CARD_ACTION_LINK,
} CardActionKind;

typedef struct {
    char name[CARD_MAX_FIELD_NAME_BYTES + 1];
    char value[CARD_MAX_FIELD_VALUE_BYTES + 1];
} CardField;

typedef struct {
    char label[CARD_MAX_LABEL_BYTES + 1];
    char value[CARD_MAX_VALUE_BYTES + 1];
} CardOption;

typedef struct {
    CardActionKind kind;
    char id[CARD_MAX_ACTION_ID_BYTES + 1];
    char label[CARD_MAX_LABEL_BYTES + 1];
    char value[CARD_MAX_VALUE_BYTES + 1];
    char url[CARD_MAX_URL_BYTES + 1];
    uint32_t option_count;
    CardOption options[CARD_MAX_OPTIONS];
} CardAction;

typedef struct {
    CardStatus status;
    char title[CARD_MAX_TITLE_BYTES + 1];
    char url[CARD_MAX_URL_BYTES + 1];
    char text[CARD_MAX_TEXT_BYTES + 1];
    uint32_t field_count;
    CardField fields[CARD_MAX_FIELDS];
    uint32_t action_count;
    CardAction actions[CARD_MAX_ACTIONS];
} Card;

bool card_split_body(StrSlice body, StrSlice *out_fallback, StrSlice *out_json);
StrSlice card_visible_text(StrSlice body);
ErrCode card_parse(StrSlice json, Card *out);
ErrCode card_validate(const Card *card);
ErrCode card_encode(const Card *card, char *out, size_t cap, size_t *out_len);
ErrCode card_make_body(StrSlice fallback, const Card *card, char *out, size_t cap, size_t *out_len);
ErrCode card_normalize_body(StrSlice body, char *out, size_t cap, size_t *out_len);
bool card_resolve_action(const Card *card, uint32_t action_index, uint32_t option_index, StrSlice *out_id,
                         StrSlice *out_value);
bool card_url_is_valid(StrSlice url);

#endif
