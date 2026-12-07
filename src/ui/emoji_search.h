#ifndef CLACK_UI_EMOJI_SEARCH_H
#define CLACK_UI_EMOJI_SEARCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

// `:shortcode:` autocomplete and picker search (Part 4). Pure logic.

typedef struct {
    bool is_custom;  // Index into the custom emote names, else the emoji table.
    uint32_t index;
} EmojiMatch;

// Minimum query length before the composer shows suggestions.
#define EMOJI_SEARCH_MIN_QUERY 2u

// Fills `out` with up to `cap` matches for `query` (case-insensitive):
// names that start with the query first, then names that contain it, each in
// table order with custom emotes after standard emoji. An empty query
// matches nothing. Returns the number of matches.
size_t emoji_search(StrSlice query, const StrSlice *custom_names, size_t custom_count, EmojiMatch *out,
                    size_t cap);

// The `:partial` being typed just before the cursor, for autocomplete. On
// success *out_start is the offset of the ':' and *out_query the name typed
// so far (without the colon). The colon must start the text or follow
// whitespace, so "10:30" and URLs do not trigger suggestions.
bool emoji_search_active_query(StrSlice text, size_t cursor, size_t *out_start, StrSlice *out_query);

#endif
