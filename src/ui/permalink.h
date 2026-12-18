#ifndef CLACK_UI_PERMALINK_H
#define CLACK_UI_PERMALINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define PERMALINK_SCHEME          "clack://"
#define PERMALINK_FP_HEX_CHARS    32u
#define PERMALINK_MAX_ID_DIGITS   19u
#define PERMALINK_MAX_URI_BYTES   80u

typedef struct {
    char hub_fp_hex[PERMALINK_FP_HEX_CHARS + 1];
    uint64_t channel_id;
    uint64_t message_id;
} Permalink;

ErrCode permalink_parse(StrSlice uri, Permalink *out);

bool permalink_normalize_fingerprint(StrSlice display, char out_hex[PERMALINK_FP_HEX_CHARS + 1]);

bool permalink_matches_hub(const Permalink *link, StrSlice display);

ErrCode permalink_format(StrSlice hub_fingerprint, uint64_t channel_id, uint64_t message_id, char *out,
                         size_t cap, size_t *out_len);

bool permalink_has_scheme(StrSlice text);

#endif
