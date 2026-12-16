#ifndef CLACK_CORE_JSON_H
#define CLACK_CORE_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// A strict, allocation-free JSON reader for small hostile documents (Part
// 21: OIDC ID tokens, JWKS files, SCIM requests). The whole text is checked
// first (UTF-8, RFC 8259 grammar, nesting at most JSON_MAX_DEPTH), then laid
// out as a flat token array the caller provides; running out of tokens is
// ERR_TOO_LARGE, never a partial result. Strings stay escaped in the source
// and are decoded on demand into caller buffers (json_string_decode).
//
// Duplicate object keys are refused: an attacker must not be able to make
// two readers see different values for the same claim.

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
    uint32_t start;  // Byte offset: strings exclude their quotes.
    uint32_t end;
    uint32_t size;   // Members of an object, elements of an array.
    uint32_t next;   // Index of the first token after this value's subtree.
} JsonToken;

// An object's members are laid out as key (STRING), value, key, value...
ErrCode json_parse(const char *text, size_t len, JsonToken *tokens, size_t cap, size_t *out_count);
// The value of `key` in the object at index `object`, or -1.
int32_t json_object_find(const char *text, const JsonToken *tokens, size_t count, int32_t object, const char *key);
// Element i of the array at index `array`, or -1.
int32_t json_array_at(const JsonToken *tokens, size_t count, int32_t array, uint32_t i);
// Unescapes a STRING token into out (NUL-terminated). ERR_BUFFER_TOO_SMALL,
// ERR_INVALID_UTF8 (e.g. lone surrogates, or an embedded NUL) as appropriate.
ErrCode json_string_decode(const char *text, const JsonToken *token, char *out, size_t cap, size_t *out_len);
bool json_string_equals(const char *text, const JsonToken *token, const char *literal);
// An integer NUMBER (no fraction or exponent) that fits int64.
ErrCode json_int64(const char *text, const JsonToken *token, int64_t *out);
ErrCode json_bool(const char *text, const JsonToken *token, bool *out);

#endif
