#include "core/str.h"

#include <string.h>

StrSlice str_from_cstr(const char *cstr) {
    StrSlice s = {0};
    if (cstr != NULL) {
        s.ptr = cstr;
        s.len = strlen(cstr);
    }
    return s;
}

StrSlice str_make(const char *ptr, size_t len) {
    StrSlice s = {.ptr = ptr, .len = len};
    return s;
}

ByteSlice bytes_make(const uint8_t *ptr, size_t len) {
    ByteSlice b = {.ptr = ptr, .len = len};
    return b;
}

bool str_equals(StrSlice a, StrSlice b) {
    if (a.len != b.len) {
        return false;
    }
    if (a.len == 0) {
        return true;
    }
    return memcmp(a.ptr, b.ptr, a.len) == 0;
}

static bool utf8_is_continuation(uint8_t byte) {
    return (byte & 0xC0u) == 0x80u;
}

static size_t utf8_sequence_length(const uint8_t *p, size_t remaining) {
    uint8_t b0 = p[0];
    if (b0 <= 0x7Fu) {
        return 1;
    }
    size_t need = 0;
    uint8_t lo = 0x80u;
    uint8_t hi = 0xBFu;
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        need = 2;
    } else if (b0 >= 0xE0u && b0 <= 0xEFu) {
        need = 3;
        if (b0 == 0xE0u) { lo = 0xA0u; }
        if (b0 == 0xEDu) { hi = 0x9Fu; }
    } else if (b0 >= 0xF0u && b0 <= 0xF4u) {
        need = 4;
        if (b0 == 0xF0u) { lo = 0x90u; }
        if (b0 == 0xF4u) { hi = 0x8Fu; }
    } else {
        return 0;
    }
    if (remaining < need) {
        return 0;
    }
    if (p[1] < lo || p[1] > hi) {
        return 0;
    }
    for (size_t i = 2; i < need; i++) {
        if (!utf8_is_continuation(p[i])) {
            return 0;
        }
    }
    return need;
}

bool utf8_is_valid(const char *ptr, size_t len) {
    if (len == 0) {
        return true;
    }
    if (ptr == NULL) {
        return false;
    }
    const uint8_t *bytes = (const uint8_t *)ptr;
    size_t i = 0;
    while (i < len) {
        size_t seq = utf8_sequence_length(&bytes[i], len - i);
        if (seq == 0) {
            return false;
        }
        i += seq;
    }
    return true;
}

size_t utf8_prev_boundary(const char *ptr, size_t len, size_t pos) {
    if (pos > len) {
        pos = len;
    }
    if (pos == 0) {
        return 0;
    }
    size_t i = pos - 1;
    while (i > 0 && utf8_is_continuation((uint8_t)ptr[i])) {
        i--;
    }
    return i;
}

size_t utf8_next_boundary(const char *ptr, size_t len, size_t pos) {
    if (pos >= len) {
        return len;
    }
    size_t i = pos + 1;
    while (i < len && utf8_is_continuation((uint8_t)ptr[i])) {
        i++;
    }
    return i;
}

size_t utf8_floor_boundary(const char *ptr, size_t len, size_t max_len) {
    if (max_len >= len) {
        return len;
    }
    size_t i = max_len;
    while (i > 0 && utf8_is_continuation((uint8_t)ptr[i])) {
        i--;
    }
    return i;
}

size_t str_copy_truncated(char *dst, size_t cap, StrSlice src) {
    if (dst == NULL || cap == 0) {
        return 0;
    }
    size_t len = utf8_floor_boundary(src.ptr, src.len, cap - 1u);
    if (len > 0) {
        memcpy(dst, src.ptr, len);
    }
    dst[len] = '\0';
    return len;
}

bool str_has_control_chars(StrSlice s, bool allow_newline_tab) {
    for (size_t i = 0; i < s.len; i++) {
        uint8_t c = (uint8_t)s.ptr[i];
        bool is_control = (c < 0x20u) || (c == 0x7Fu);
        if (!is_control) {
            continue;
        }
        if (allow_newline_tab && (c == '\n' || c == '\t')) {
            continue;
        }
        return true;
    }
    return false;
}
