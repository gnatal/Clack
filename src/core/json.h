#ifndef CLACK_CORE_JSON_H
#define CLACK_CORE_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

#define JSON_MAX_DEPTH 16u

typedef enum {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT,
} JsonType;

typedef struct {
    JsonType type;
    uint32_t start;
    uint32_t end;
    uint32_t size;
    uint32_t next;
} JsonToken;

ErrCode json_parse(const char *text, size_t len, JsonToken *tokens, size_t cap, size_t *out_count);
int32_t json_object_find(const char *text, const JsonToken *tokens, size_t count, int32_t object, const char *key);
int32_t json_array_at(const JsonToken *tokens, size_t count, int32_t array, uint32_t i);
ErrCode json_string_decode(const char *text, const JsonToken *token, char *out, size_t cap, size_t *out_len);
bool json_string_equals(const char *text, const JsonToken *token, const char *literal);
ErrCode json_int64(const char *text, const JsonToken *token, int64_t *out);
ErrCode json_bool(const char *text, const JsonToken *token, bool *out);

#endif
