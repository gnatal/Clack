#ifndef CLACK_CORE_STR_H
#define CLACK_CORE_STR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Non-owning, length-tracked views. They are NOT guaranteed to be
// NUL-terminated; always use .len.
typedef struct {
    const char *ptr;
    size_t len;
} StrSlice;

typedef struct {
    const uint8_t *ptr;
    size_t len;
} ByteSlice;

// Builds a slice from a NUL-terminated string (NULL yields an empty slice).
StrSlice str_from_cstr(const char *cstr);
StrSlice str_make(const char *ptr, size_t len);
ByteSlice bytes_make(const uint8_t *ptr, size_t len);
bool str_equals(StrSlice a, StrSlice b);

// Strict UTF-8 validation: rejects overlong encodings, UTF-16 surrogates,
// code points above U+10FFFF and truncated sequences.
bool utf8_is_valid(const char *ptr, size_t len);

// Cursor helpers for text known to be valid UTF-8. Positions are byte offsets
// that always land on code point boundaries.
size_t utf8_prev_boundary(const char *ptr, size_t len, size_t pos);
size_t utf8_next_boundary(const char *ptr, size_t len, size_t pos);
// Largest code point boundary <= max_len (for safe truncation).
size_t utf8_floor_boundary(const char *ptr, size_t len, size_t max_len);

// True if the text holds ASCII control characters (C0 or DEL). '\n' and '\t'
// are permitted when allow_newline_tab is set.
bool str_has_control_chars(StrSlice s, bool allow_newline_tab);

#endif
