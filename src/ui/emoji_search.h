#ifndef CLACK_UI_EMOJI_SEARCH_H
#define CLACK_UI_EMOJI_SEARCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

typedef struct {
    bool is_custom;
    uint32_t index;
} EmojiMatch;

#define EMOJI_SEARCH_MIN_QUERY 2u

size_t emoji_search(StrSlice query, const StrSlice *custom_names, size_t custom_count, EmojiMatch *out,
                    size_t cap);

bool emoji_search_active_query(StrSlice text, size_t cursor, size_t *out_start, StrSlice *out_query);

#endif
