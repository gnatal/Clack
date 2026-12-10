#ifndef CLACK_CORE_PROFILE_H
#define CLACK_CORE_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/str.h"

// Accounts and profiles (Part 5): the limits and validation rules shared by
// the wire protocol, the hub, the local database and the UI, so every layer
// accepts exactly the same values.
//
// The user name (`alice`, ASCII, see proto_user_name_is_valid) stays the
// account's identity. The display name is free Unicode text and is never
// used to identify anyone: the UI always shows the @name next to it.

// --- Passwords -------------------------------------------------------------

#define PASSWORD_MIN_BYTES 8u
#define PASSWORD_MAX_BYTES 128u

// Valid UTF-8, 8..128 bytes, no control characters. Long passphrases are
// welcome; the cap only bounds the work an attacker can make the hub do.
bool password_is_valid(StrSlice password);

// --- Password reset codes --------------------------------------------------

// A one-time code the hub's operator hands out (clack_server --reset-code)
// so a person who forgot their password can choose a new one. 20 symbols of
// Crockford's base32 alphabet: 100 random bits, read aloud without 0/O or
// 1/I/L confusion. On the wire and in the hub it is always canonical.
#define RESET_CODE_CHARS 20u
#define RESET_CODE_GROUP 5u  // Shown as XXXXX-XXXXX-XXXXX-XXXXX.

extern const char RESET_CODE_ALPHABET[32];

// Exactly RESET_CODE_CHARS symbols of RESET_CODE_ALPHABET (canonical form).
bool reset_code_is_valid(StrSlice code);
// What a person typed ("abcde-fghjk ...", any case, O for 0, I/L for 1) to
// the canonical form. False, with `out` emptied, when it is no code.
bool reset_code_normalize(StrSlice typed, char out[RESET_CODE_CHARS + 1]);

// --- Profile text ----------------------------------------------------------

#define PROFILE_MAX_DISPLAY_NAME_BYTES 64u
#define PROFILE_MAX_STATUS_BYTES       128u
#define PROFILE_MAX_BIO_BYTES          512u

// Each may be empty (empty display name = show the user name). All must be
// valid UTF-8 with no control characters (the bio may hold '\n') and no
// bidirectional control characters (U+202A..U+202E, U+2066..U+2069, ...),
// which could make a name display as something else ("Trojan Source").
bool profile_display_name_is_valid(StrSlice text);
bool profile_status_is_valid(StrSlice text);
bool profile_bio_is_valid(StrSlice text);

// --- Rich profile fields (Part 15, protocol v14) ----------------------------

// The status emoji is a shortcode or custom emote name (emoji_name_is_valid),
// never raw emoji bytes: the client renders it exactly like a reaction.
#define PROFILE_MAX_STATUS_EMOJI_BYTES 32u
#define PROFILE_MAX_PRONOUNS_BYTES     32u
#define PROFILE_MAX_TITLE_BYTES        64u
// An IANA zone name such as "America/Sao_Paulo" (display only; the live
// local time comes from utc_offset_min, which the owner's client refreshes).
#define PROFILE_MAX_TIMEZONE_BYTES     48u
#define PROFILE_MIN_UTC_OFFSET_MIN     (-720)
#define PROFILE_MAX_UTC_OFFSET_MIN     840
// Admin-defined custom fields (clack-server.toml [workspace] profile_fields).
#define PROFILE_MAX_CUSTOM_FIELDS      8u
#define PROFILE_MAX_FIELD_LABEL_BYTES  32u
#define PROFILE_MAX_FIELD_VALUE_BYTES  128u

// One custom field value. `index` names the hub's field definition.
typedef struct {
    uint8_t index;   // < PROFILE_MAX_CUSTOM_FIELDS
    StrSlice value;  // profile_field_value_is_valid, never empty.
} ProfileField;

// Everything v14 adds to a profile. Slices are non-owning.
typedef struct {
    StrSlice status_emoji;         // Empty: none.
    int64_t status_expires_at_ms;  // Wall clock; 0 = never clears.
    StrSlice pronouns;
    StrSlice title;
    StrSlice timezone;
    int16_t utc_offset_min;        // PROFILE_MIN_UTC_OFFSET_MIN..MAX.
    uint8_t field_count;           // <= PROFILE_MAX_CUSTOM_FIELDS.
    ProfileField fields[PROFILE_MAX_CUSTOM_FIELDS];  // Strictly increasing index.
} ProfileExtras;

bool profile_status_emoji_is_valid(StrSlice name);  // Empty, or a valid emoji/emote name.
bool profile_pronouns_is_valid(StrSlice text);
bool profile_title_is_valid(StrSlice text);
// Empty, or 1..48 bytes of [A-Za-z0-9_+-/] not starting or ending with '/'.
bool profile_timezone_is_valid(StrSlice zone);
bool profile_utc_offset_is_valid(int32_t minutes);
// Labels are never empty; values are single-line text, never empty.
bool profile_field_label_is_valid(StrSlice label);
bool profile_field_value_is_valid(StrSlice value);
// Every field above, plus the custom field ordering rule.
bool profile_extras_is_valid(const ProfileExtras *extras);

// An owned, NUL-terminated copy of ProfileExtras: what commands, events and
// the client directory hold (slices point into buffers that do not live on).
// Custom fields are stored by index; an empty value means "not set".
typedef struct {
    char status_emoji[PROFILE_MAX_STATUS_EMOJI_BYTES + 1];
    int64_t status_expires_at_ms;
    char pronouns[PROFILE_MAX_PRONOUNS_BYTES + 1];
    char title[PROFILE_MAX_TITLE_BYTES + 1];
    char timezone[PROFILE_MAX_TIMEZONE_BYTES + 1];
    int16_t utc_offset_min;
    char field_values[PROFILE_MAX_CUSTOM_FIELDS][PROFILE_MAX_FIELD_VALUE_BYTES + 1];
} ProfileExtrasText;

// Copies validated extras (profile_extras_is_valid) into owned storage.
void profile_extras_to_text(const ProfileExtras *extras, ProfileExtrasText *out);
// A slice view of the owned copy (valid while `text` is). Empty field
// values are skipped, so the result is in canonical form.
ProfileExtras profile_extras_view(const ProfileExtrasText *text);
// Field by field (never memcmp: padding bytes are unspecified).
bool profile_extras_text_equal(const ProfileExtrasText *a, const ProfileExtrasText *b);

// --- Avatars ---------------------------------------------------------------

// What a client may upload as the source of an avatar (the hub re-encodes
// it). The client already crops and shrinks the picture it uploads to
// AVATAR_UPLOAD_PX, so real uploads are far smaller than this cap.
#define AVATAR_MAX_SOURCE_BYTES (2u * 1024u * 1024u)
#define AVATAR_MAX_SOURCE_SIDE  2048u
#define AVATAR_UPLOAD_PX        512u
// The two renditions the hub serves: the large one for profile cards and
// the settings dialog, the small one for the feed and the member list.
#define AVATAR_LARGE_PX 256u
#define AVATAR_SMALL_PX 64u
// A rendition is a PNG of at most AVATAR_LARGE_PX square: 256*256*4 bytes
// of pixels plus PNG overhead is the worst case for incompressible noise.
#define AVATAR_MAX_BYTES (320u * 1024u)
// What a person may pick in the file dialog (it is cropped and shrunk
// locally before anything is sent).
#define AVATAR_MAX_PICK_BYTES (20u * 1024u * 1024u)
#define AVATAR_MAX_PICK_SIDE  8192u

typedef struct {
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;  // 1..AVATAR_MAX_BYTES.
} AvatarRef;

// A user's avatar as the hub announces it: both renditions, or none.
typedef struct {
    bool has_avatar;
    AvatarRef small;
    AvatarRef large;
} AvatarPair;

bool avatar_ref_is_valid(const AvatarRef *ref);
bool avatar_pair_is_valid(const AvatarPair *pair);
bool avatar_pair_equal(const AvatarPair *a, const AvatarPair *b);

#endif
