#ifndef CLACK_CORE_ATTACHMENT_H
#define CLACK_CORE_ATTACHMENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

// Metadata of a file attached to a chat message (Part 3). A plain value type
// shared by the protocol, the local database and the UI, so each layer does
// not need its own copy of the same struct.
//
// The file itself is a "blob" addressed by its SHA-256 digest. The display
// name is ONLY ever shown to the user: it never becomes part of a path on
// disk (CLAUDE.md §1, path traversal). Files are cached under their hex digest.

#define ATTACH_SHA256_BYTES   32u
#define ATTACH_HEX_CHARS      (ATTACH_SHA256_BYTES * 2u)
// Largest file that can be attached. Checked before any allocation, on both
// ends of every transfer.
#define ATTACH_MAX_BYTES      (25u * 1024u * 1024u)
#define ATTACH_MAX_NAME_BYTES 128u
// Upper bound for the layout hints (width/height) carried with images and
// videos. Real dimensions are re-checked when the file is decoded.
#define ATTACH_MAX_DIMENSION  16384u
#define ATTACH_MAX_DURATION_MS (24u * 60u * 60u * 1000u)

// Wire values: never renumber.
typedef enum {
    ATTACH_KIND_FILE  = 0,  // Anything else: offered for saving only.
    ATTACH_KIND_IMAGE = 1,  // Rendered inline.
    ATTACH_KIND_AUDIO = 2,  // Inline player.
    ATTACH_KIND_VIDEO = 3,  // Inline player with thumbnail.
} AttachKind;

typedef struct {
    uint8_t sha256[ATTACH_SHA256_BYTES];
    uint64_t size;          // 1..ATTACH_MAX_BYTES.
    AttachKind kind;
    uint16_t width;         // Layout hints from the sender; 0 = unknown.
    uint16_t height;
    uint32_t duration_ms;   // Audio/video hint from the sender; 0 = unknown.
    uint8_t name_len;       // 1..ATTACH_MAX_NAME_BYTES.
    char name[ATTACH_MAX_NAME_BYTES + 1];  // NUL-terminated, validated.
} Attachment;

bool attach_kind_is_valid(uint8_t value);

// Display names: valid UTF-8, 1..128 bytes, no control characters and no
// path separators ('/' or '\\'), and not "." or "..".
bool attachment_name_is_valid(StrSlice name);
// Every field in range and the name valid.
bool attachment_is_valid(const Attachment *att);

// Builds a valid display name from a local path: takes the last path
// component, replaces control characters and separators with '_', and
// truncates on a UTF-8 boundary. Falls back to "file" if nothing is left.
// Writes into att->name / att->name_len.
void attachment_set_name_from_path(Attachment *att, StrSlice path);
// Copies an already validated name. Returns false (and leaves att unchanged)
// if the name is invalid.
bool attachment_set_name(Attachment *att, StrSlice name);
StrSlice attachment_name(const Attachment *att);

// Lowercase hex of a digest, NUL-terminated (65 bytes).
void attachment_hex(const uint8_t sha256[ATTACH_SHA256_BYTES], char out[ATTACH_HEX_CHARS + 1]);
bool attachment_sha_equal(const uint8_t a[ATTACH_SHA256_BYTES], const uint8_t b[ATTACH_SHA256_BYTES]);

#endif
