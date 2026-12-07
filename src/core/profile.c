#include "core/profile.h"

#include <string.h>

#include "core/unicode.h"

bool password_is_valid(StrSlice password) {
    if (password.ptr == NULL || password.len < PASSWORD_MIN_BYTES || password.len > PASSWORD_MAX_BYTES) {
        return false;
    }
    return utf8_is_valid(password.ptr, password.len) && !str_has_control_chars(password, false);
}

// Valid UTF-8 within max_len, no control characters (except '\n' when
// allowed) and no bidi controls.
static bool profile_text_is_valid(StrSlice text, size_t max_len, bool allow_newline) {
    if (text.len == 0) {
        return true;
    }
    if (text.ptr == NULL || text.len > max_len || !utf8_is_valid(text.ptr, text.len)) {
        return false;
    }
    for (size_t i = 0; i < text.len; i++) {
        unsigned char c = (unsigned char)text.ptr[i];
        bool is_control = c < 0x20u || c == 0x7Fu;
        if (is_control && !(allow_newline && c == '\n')) {
            return false;  // Tabs too: they would misalign a one-line field.
        }
    }
    size_t pos = 0;
    uint32_t cp = 0;
    size_t step = 0;
    while ((step = utf8_decode(text.ptr, text.len, pos, &cp)) > 0) {
        if (unicode_is_bidi_control(cp)) {
            return false;
        }
        pos += step;
    }
    return true;
}

bool profile_display_name_is_valid(StrSlice text) {
    return profile_text_is_valid(text, PROFILE_MAX_DISPLAY_NAME_BYTES, false);
}

bool profile_status_is_valid(StrSlice text) {
    return profile_text_is_valid(text, PROFILE_MAX_STATUS_BYTES, false);
}

bool profile_bio_is_valid(StrSlice text) {
    return profile_text_is_valid(text, PROFILE_MAX_BIO_BYTES, true);
}

bool avatar_ref_is_valid(const AvatarRef *ref) {
    return ref != NULL && ref->size >= 1 && ref->size <= AVATAR_MAX_BYTES;
}

bool avatar_pair_is_valid(const AvatarPair *pair) {
    if (pair == NULL) {
        return false;
    }
    if (!pair->has_avatar) {
        return true;
    }
    return avatar_ref_is_valid(&pair->small) && avatar_ref_is_valid(&pair->large);
}

bool avatar_pair_equal(const AvatarPair *a, const AvatarPair *b) {
    if (a->has_avatar != b->has_avatar) {
        return false;
    }
    if (!a->has_avatar) {
        return true;
    }
    return a->small.size == b->small.size && a->large.size == b->large.size &&
           memcmp(a->small.sha256, b->small.sha256, ATTACH_SHA256_BYTES) == 0 &&
           memcmp(a->large.sha256, b->large.sha256, ATTACH_SHA256_BYTES) == 0;
}
