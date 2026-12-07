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
