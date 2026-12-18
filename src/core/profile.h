#ifndef CLACK_CORE_PROFILE_H
#define CLACK_CORE_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/str.h"

#define PASSWORD_MIN_BYTES 8u
#define PASSWORD_MAX_BYTES 128u

bool password_is_valid(StrSlice password);

#define RESET_CODE_CHARS 20u
#define RESET_CODE_GROUP 5u

extern const char RESET_CODE_ALPHABET[32];

bool reset_code_is_valid(StrSlice code);
bool reset_code_normalize(StrSlice typed, char out[RESET_CODE_CHARS + 1]);

#define PROFILE_MAX_DISPLAY_NAME_BYTES 64u
#define PROFILE_MAX_STATUS_BYTES       128u
#define PROFILE_MAX_BIO_BYTES          512u

bool profile_display_name_is_valid(StrSlice text);
bool profile_status_is_valid(StrSlice text);
bool profile_bio_is_valid(StrSlice text);

#define PROFILE_MAX_STATUS_EMOJI_BYTES 32u
#define PROFILE_MAX_PRONOUNS_BYTES     32u
#define PROFILE_MAX_TITLE_BYTES        64u
#define PROFILE_MAX_TIMEZONE_BYTES     48u
#define PROFILE_MIN_UTC_OFFSET_MIN     (-720)
#define PROFILE_MAX_UTC_OFFSET_MIN     840
#define PROFILE_MAX_CUSTOM_FIELDS      8u
#define PROFILE_MAX_FIELD_LABEL_BYTES  32u
#define PROFILE_MAX_FIELD_VALUE_BYTES  128u

typedef struct {
    uint8_t index;
    StrSlice value;
} ProfileField;

typedef struct {
    StrSlice status_emoji;
    int64_t status_expires_at_ms;
    StrSlice pronouns;
    StrSlice title;
    StrSlice timezone;
    int16_t utc_offset_min;
    uint8_t field_count;
    ProfileField fields[PROFILE_MAX_CUSTOM_FIELDS];
} ProfileExtras;

bool profile_status_emoji_is_valid(StrSlice name);
bool profile_pronouns_is_valid(StrSlice text);
bool profile_title_is_valid(StrSlice text);
bool profile_timezone_is_valid(StrSlice zone);
bool profile_utc_offset_is_valid(int32_t minutes);
bool profile_field_label_is_valid(StrSlice label);
bool profile_field_value_is_valid(StrSlice value);
bool profile_extras_is_valid(const ProfileExtras *extras);

typedef struct {
    char status_emoji[PROFILE_MAX_STATUS_EMOJI_BYTES + 1];
    int64_t status_expires_at_ms;
    char pronouns[PROFILE_MAX_PRONOUNS_BYTES + 1];
    char title[PROFILE_MAX_TITLE_BYTES + 1];
    char timezone[PROFILE_MAX_TIMEZONE_BYTES + 1];
    int16_t utc_offset_min;
    char field_values[PROFILE_MAX_CUSTOM_FIELDS][PROFILE_MAX_FIELD_VALUE_BYTES + 1];
} ProfileExtrasText;

void profile_extras_to_text(const ProfileExtras *extras, ProfileExtrasText *out);
ProfileExtras profile_extras_view(const ProfileExtrasText *text);
bool profile_extras_text_equal(const ProfileExtrasText *a, const ProfileExtrasText *b);

#define AVATAR_MAX_SOURCE_BYTES (2u * 1024u * 1024u)
#define AVATAR_MAX_SOURCE_SIDE  2048u
#define AVATAR_UPLOAD_PX        512u
#define AVATAR_LARGE_PX 256u
#define AVATAR_SMALL_PX 64u
#define AVATAR_MAX_BYTES (320u * 1024u)
#define AVATAR_MAX_PICK_BYTES (20u * 1024u * 1024u)
#define AVATAR_MAX_PICK_SIDE  8192u

typedef struct {
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;
} AvatarRef;

typedef struct {
    bool has_avatar;
    AvatarRef small;
    AvatarRef large;
} AvatarPair;

bool avatar_ref_is_valid(const AvatarRef *ref);
bool avatar_pair_is_valid(const AvatarPair *pair);
bool avatar_pair_equal(const AvatarPair *a, const AvatarPair *b);

#endif
