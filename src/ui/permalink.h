#ifndef CLACK_UI_PERMALINK_H
#define CLACK_UI_PERMALINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// clack:// message permalinks (Part 14A). Pure and SDL-free.
//
//   clack://<hub_fingerprint>/<channel_id>/<message_id>
//
// <hub_fingerprint> is the hub identity fingerprint as 32 lowercase hex
// digits (the "ab12 cd34 ..." display form without spaces). The ids are
// decimal, non-zero, without leading zeros or a sign, and fit in an int64.
//
// Security: a URI arrives from the command line, a drag-and-drop or the OS
// URL handler, so it is hostile input. The parser accepts exactly the shape
// above: no query, fragment, user info, port, percent-encoding, whitespace,
// extra path segments or trailing slash, and nothing past
// PERMALINK_MAX_URI_BYTES. A parsed link only names a hub; callers must
// still match it against a workspace that is already configured locally and
// must never connect to a new hub or send anything because of it.

#define PERMALINK_SCHEME          "clack://"
#define PERMALINK_FP_HEX_CHARS    32u
#define PERMALINK_MAX_ID_DIGITS   19u   // INT64_MAX has 19 digits.
// "clack://" + 32 + "/" + 19 + "/" + 19 = 80.
#define PERMALINK_MAX_URI_BYTES   80u

typedef struct {
    char hub_fp_hex[PERMALINK_FP_HEX_CHARS + 1];  // Lowercase, NUL-terminated.
    uint64_t channel_id;
    uint64_t message_id;
} Permalink;

// ERR_OK and *out filled, or ERR_MALFORMED_PACKET for anything else
// (ERR_INVALID_ARG for NULL pointers). *out is untouched on failure.
ErrCode permalink_parse(StrSlice uri, Permalink *out);

// Turns a display fingerprint ("ab12 cd34 ...", spaces optional) into the
// 32-digit lowercase form. False unless it holds exactly 32 hex digits.
bool permalink_normalize_fingerprint(StrSlice display, char out_hex[PERMALINK_FP_HEX_CHARS + 1]);

// True when `display` (a pinned hub fingerprint) is the hub `link` names.
bool permalink_matches_hub(const Permalink *link, StrSlice display);

// Writes the URI and its length (without NUL). ERR_BUFFER_TOO_SMALL when
// `cap` cannot hold it plus a NUL; ERR_INVALID_ARG for a bad fingerprint or
// zero / oversized ids.
ErrCode permalink_format(StrSlice hub_fingerprint, uint64_t channel_id, uint64_t message_id, char *out,
                         size_t cap, size_t *out_len);

// True when the text looks like it was meant as a permalink (starts with the
// scheme, any case), so callers can tell "not a link" from "a bad link".
bool permalink_has_scheme(StrSlice text);

#endif
