#ifndef CLACK_CORE_STR_H
#define CLACK_CORE_STR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *ptr;
    size_t len;
} StrSlice;

typedef struct {
    const uint8_t *ptr;
    size_t len;
} ByteSlice;

StrSlice str_from_cstr(const char *cstr);
StrSlice str_make(const char *ptr, size_t len);
ByteSlice bytes_make(const uint8_t *ptr, size_t len);
bool str_equals(StrSlice a, StrSlice b);

bool utf8_is_valid(const char *ptr, size_t len);

size_t utf8_prev_boundary(const char *ptr, size_t len, size_t pos);
size_t utf8_next_boundary(const char *ptr, size_t len, size_t pos);
size_t utf8_floor_boundary(const char *ptr, size_t len, size_t max_len);

bool str_has_control_chars(StrSlice s, bool allow_newline_tab);

#endif
