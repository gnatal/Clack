#include "core/attachment.h"

#include <string.h>

bool attach_kind_is_valid(uint8_t value) {
    return value <= (uint8_t)ATTACH_KIND_VIDEO;
}

static bool attach_char_is_forbidden(char c) {
    return c == '/' || c == '\\';
}

bool attachment_name_is_valid(StrSlice name) {
    if (name.ptr == NULL || name.len == 0 || name.len > ATTACH_MAX_NAME_BYTES) {
        return false;
    }
    if (!utf8_is_valid(name.ptr, name.len) || str_has_control_chars(name, false)) {
        return false;
    }
    for (size_t i = 0; i < name.len; i++) {
        if (attach_char_is_forbidden(name.ptr[i])) {
            return false;
        }
    }
    // "." and ".." are never useful as display names and look like paths.
    bool is_dots = (name.len == 1 && name.ptr[0] == '.') ||
                   (name.len == 2 && name.ptr[0] == '.' && name.ptr[1] == '.');
    return !is_dots;
}

bool attachment_is_valid(const Attachment *att) {
    if (att == NULL || !attach_kind_is_valid((uint8_t)att->kind)) {
        return false;
    }
    if (att->size == 0 || att->size > ATTACH_MAX_BYTES) {
        return false;
    }
    if (att->width > ATTACH_MAX_DIMENSION || att->height > ATTACH_MAX_DIMENSION ||
        att->duration_ms > ATTACH_MAX_DURATION_MS) {
        return false;
    }
    if (att->name_len == 0 || att->name_len > ATTACH_MAX_NAME_BYTES || att->name[att->name_len] != '\0') {
        return false;
    }
    return attachment_name_is_valid(str_make(att->name, att->name_len));
}

bool attachment_set_name(Attachment *att, StrSlice name) {
    if (att == NULL || !attachment_name_is_valid(name)) {
        return false;
    }
    memcpy(att->name, name.ptr, name.len);
    att->name[name.len] = '\0';
    att->name_len = (uint8_t)name.len;
    return true;
}

// The bytes after the last separator.
static StrSlice attach_last_component(StrSlice path) {
    size_t start = 0;
    for (size_t i = 0; i < path.len; i++) {
        if (attach_char_is_forbidden(path.ptr[i])) {
            start = i + 1;
        }
    }
    return str_make(path.ptr + start, path.len - start);
}

void attachment_set_name_from_path(Attachment *att, StrSlice path) {
    if (att == NULL) {
        return;
    }
    StrSlice base = (path.ptr != NULL) ? attach_last_component(path) : str_make("", 0);
    // Invalid UTF-8 cannot be repaired safely; fall back to a generic name.
    size_t len = 0;
    if (base.len > 0 && utf8_is_valid(base.ptr, base.len)) {
        len = utf8_floor_boundary(base.ptr, base.len, ATTACH_MAX_NAME_BYTES);
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)base.ptr[i];
        bool is_control = c < 0x20u || c == 0x7Fu;
        att->name[i] = (is_control || attach_char_is_forbidden((char)c)) ? '_' : (char)c;
    }
    att->name[len] = '\0';
    att->name_len = (uint8_t)len;
    if (!attachment_name_is_valid(str_make(att->name, att->name_len))) {
        memcpy(att->name, "file", 5);
        att->name_len = 4;
    }
}

StrSlice attachment_name(const Attachment *att) {
    return str_make(att->name, att->name_len);
}

void attachment_hex(const uint8_t sha256[ATTACH_SHA256_BYTES], char out[ATTACH_HEX_CHARS + 1]) {
    static const char DIGITS[] = "0123456789abcdef";
    for (size_t i = 0; i < ATTACH_SHA256_BYTES; i++) {
        out[i * 2u] = DIGITS[sha256[i] >> 4];
        out[i * 2u + 1u] = DIGITS[sha256[i] & 0x0Fu];
    }
    out[ATTACH_HEX_CHARS] = '\0';
}

bool attachment_sha_equal(const uint8_t a[ATTACH_SHA256_BYTES], const uint8_t b[ATTACH_SHA256_BYTES]) {
    // Digests are public identifiers, not secrets: memcmp is fine here.
    return memcmp(a, b, ATTACH_SHA256_BYTES) == 0;
}
