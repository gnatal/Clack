#include "core/profile.h"

#include <string.h>

#include "core/emoji_data.h"
#include "core/unicode.h"

bool password_is_valid(StrSlice password) {
    if (password.ptr == NULL || password.len < PASSWORD_MIN_BYTES || password.len > PASSWORD_MAX_BYTES) {
        return false;
    }
    return utf8_is_valid(password.ptr, password.len) && !str_has_control_chars(password, false);
}

const char RESET_CODE_ALPHABET[32] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E', 'F',
                                      'G', 'H', 'J', 'K', 'M', 'N', 'P', 'Q', 'R', 'S', 'T', 'V', 'W', 'X', 'Y', 'Z'};

static bool reset_code_symbol_is_valid(char c) {
    for (size_t i = 0; i < sizeof(RESET_CODE_ALPHABET); i++) {
        if (RESET_CODE_ALPHABET[i] == c) {
            return true;
        }
    }
    return false;
}

bool reset_code_is_valid(StrSlice code) {
    if (code.ptr == NULL || code.len != RESET_CODE_CHARS) {
        return false;
    }
    for (size_t i = 0; i < code.len; i++) {
        if (!reset_code_symbol_is_valid(code.ptr[i])) {
            return false;
        }
    }
    return true;
}

// Crockford's reading rules: case-insensitive, O means 0, I and L mean 1.
static char reset_code_canonical_symbol(char c) {
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    if (c == 'O') {
        return '0';
    }
    if (c == 'I' || c == 'L') {
        return '1';
    }
    return c;
}

bool reset_code_normalize(StrSlice typed, char out[RESET_CODE_CHARS + 1]) {
    size_t n = 0;
    out[0] = '\0';
    if (typed.ptr == NULL) {
        return false;
    }
    for (size_t i = 0; i < typed.len; i++) {
        char c = typed.ptr[i];
        if (c == '-' || c == ' ') {
            continue;  // Group separators, as printed or as typed.
        }
        c = reset_code_canonical_symbol(c);
        if (n == RESET_CODE_CHARS || !reset_code_symbol_is_valid(c)) {
            out[0] = '\0';
            return false;
        }
        out[n] = c;
        n++;
    }
    out[n] = '\0';
    if (n != RESET_CODE_CHARS) {
        out[0] = '\0';
        return false;
    }
    return true;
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

// --- Part 15 rich profile fields ---------------------------------------------

bool profile_status_emoji_is_valid(StrSlice name) {
    return name.len == 0 || (name.len <= PROFILE_MAX_STATUS_EMOJI_BYTES && emoji_name_is_valid(name));
}

bool profile_pronouns_is_valid(StrSlice text) {
    return profile_text_is_valid(text, PROFILE_MAX_PRONOUNS_BYTES, false);
}

bool profile_title_is_valid(StrSlice text) {
    return profile_text_is_valid(text, PROFILE_MAX_TITLE_BYTES, false);
}

static bool profile_zone_char_is_valid(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '+' || c == '-' || c == '/';
}

bool profile_timezone_is_valid(StrSlice zone) {
    if (zone.len == 0) {
        return true;
    }
    if (zone.ptr == NULL || zone.len > PROFILE_MAX_TIMEZONE_BYTES || zone.ptr[0] == '/' ||
        zone.ptr[zone.len - 1] == '/') {
        return false;
    }
    for (size_t i = 0; i < zone.len; i++) {
        if (!profile_zone_char_is_valid(zone.ptr[i])) {
            return false;
        }
    }
    return true;
}

bool profile_utc_offset_is_valid(int32_t minutes) {
    return minutes >= PROFILE_MIN_UTC_OFFSET_MIN && minutes <= PROFILE_MAX_UTC_OFFSET_MIN;
}

bool profile_field_label_is_valid(StrSlice label) {
    return label.len > 0 && profile_text_is_valid(label, PROFILE_MAX_FIELD_LABEL_BYTES, false);
}

bool profile_field_value_is_valid(StrSlice value) {
    return value.len > 0 && profile_text_is_valid(value, PROFILE_MAX_FIELD_VALUE_BYTES, false);
}

bool profile_extras_is_valid(const ProfileExtras *extras) {
    if (extras == NULL || extras->status_expires_at_ms < 0 || extras->field_count > PROFILE_MAX_CUSTOM_FIELDS) {
        return false;
    }
    if (!profile_status_emoji_is_valid(extras->status_emoji) || !profile_pronouns_is_valid(extras->pronouns) ||
        !profile_title_is_valid(extras->title) || !profile_timezone_is_valid(extras->timezone) ||
        !profile_utc_offset_is_valid(extras->utc_offset_min)) {
        return false;
    }
    // One canonical order (strictly increasing index) so a value can never
    // appear twice and two equal profiles always encode alike.
    for (uint8_t i = 0; i < extras->field_count; i++) {
        const ProfileField *field = &extras->fields[i];
        bool is_ordered = (i == 0) || field->index > extras->fields[i - 1].index;
        if (field->index >= PROFILE_MAX_CUSTOM_FIELDS || !is_ordered ||
            !profile_field_value_is_valid(field->value)) {
            return false;
        }
    }
    return true;
}

static void profile_copy_text(char *out, size_t cap, StrSlice text) {
    size_t len = (text.len < cap) ? text.len : cap - 1u;
    if (len > 0) {
        memcpy(out, text.ptr, len);
    }
    out[len] = '\0';
}

void profile_extras_to_text(const ProfileExtras *extras, ProfileExtrasText *out) {
    ProfileExtrasText text = {0};
    profile_copy_text(text.status_emoji, sizeof(text.status_emoji), extras->status_emoji);
    text.status_expires_at_ms = extras->status_expires_at_ms;
    profile_copy_text(text.pronouns, sizeof(text.pronouns), extras->pronouns);
    profile_copy_text(text.title, sizeof(text.title), extras->title);
    profile_copy_text(text.timezone, sizeof(text.timezone), extras->timezone);
    text.utc_offset_min = extras->utc_offset_min;
    for (uint8_t i = 0; i < extras->field_count && i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
        uint8_t index = extras->fields[i].index;
        if (index < PROFILE_MAX_CUSTOM_FIELDS) {
            profile_copy_text(text.field_values[index], sizeof(text.field_values[index]), extras->fields[i].value);
        }
    }
    *out = text;
}

ProfileExtras profile_extras_view(const ProfileExtrasText *text) {
    ProfileExtras extras = {0};
    extras.status_emoji = str_from_cstr(text->status_emoji);
    extras.status_expires_at_ms = text->status_expires_at_ms;
    extras.pronouns = str_from_cstr(text->pronouns);
    extras.title = str_from_cstr(text->title);
    extras.timezone = str_from_cstr(text->timezone);
    extras.utc_offset_min = text->utc_offset_min;
    for (uint8_t i = 0; i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
        if (text->field_values[i][0] != '\0') {
            extras.fields[extras.field_count].index = i;
            extras.fields[extras.field_count].value = str_from_cstr(text->field_values[i]);
            extras.field_count++;
        }
    }
    return extras;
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

bool profile_extras_text_equal(const ProfileExtrasText *a, const ProfileExtrasText *b) {
    if (a == NULL || b == NULL) {
        return a == b;
    }
    bool is_equal = a->status_expires_at_ms == b->status_expires_at_ms && a->utc_offset_min == b->utc_offset_min &&
                    strcmp(a->status_emoji, b->status_emoji) == 0 && strcmp(a->pronouns, b->pronouns) == 0 &&
                    strcmp(a->title, b->title) == 0 && strcmp(a->timezone, b->timezone) == 0;
    for (size_t i = 0; is_equal && i < PROFILE_MAX_CUSTOM_FIELDS; i++) {
        is_equal = strcmp(a->field_values[i], b->field_values[i]) == 0;
    }
    return is_equal;
}
