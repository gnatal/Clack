#include "ui/emoji_search.h"

#include <string.h>

#include "core/emoji_data.h"

static char es_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

// 0 = no match, 1 = contains the query, 2 = starts with it.
static int es_rank(StrSlice name, StrSlice query) {
    if (query.len == 0 || query.len > name.len) {
        return 0;
    }
    for (size_t start = 0; start + query.len <= name.len; start++) {
        size_t i = 0;
        while (i < query.len && name.ptr[start + i] == es_lower(query.ptr[i])) {
            i++;
        }
        if (i == query.len) {
            return (start == 0) ? 2 : 1;
        }
    }
    return 0;
}

// Appends matches of exactly rank `want` from both tables.
static size_t es_collect(StrSlice query, int want, const StrSlice *custom_names, size_t custom_count,
                         EmojiMatch *out, size_t count, size_t cap) {
    size_t total = emoji_count();
    for (size_t i = 0; i < total && count < cap; i++) {
        if (es_rank(str_from_cstr(emoji_at(i)->name), query) == want) {
            out[count++] = (EmojiMatch){.is_custom = false, .index = (uint32_t)i};
        }
    }
    for (size_t i = 0; i < custom_count && count < cap; i++) {
        if (es_rank(custom_names[i], query) == want) {
            out[count++] = (EmojiMatch){.is_custom = true, .index = (uint32_t)i};
        }
    }
    return count;
}

size_t emoji_search(StrSlice query, const StrSlice *custom_names, size_t custom_count, EmojiMatch *out,
                    size_t cap) {
    if (out == NULL || cap == 0 || query.len == 0 || query.len > EMOJI_MAX_NAME_BYTES ||
        (custom_names == NULL && custom_count > 0)) {
        return 0;
    }
    size_t count = es_collect(query, 2, custom_names, custom_count, out, 0, cap);
    return es_collect(query, 1, custom_names, custom_count, out, count, cap);
}

static bool es_is_query_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '+' || c == '-';
}

bool emoji_search_active_query(StrSlice text, size_t cursor, size_t *out_start, StrSlice *out_query) {
    if (out_start == NULL || out_query == NULL || cursor > text.len) {
        return false;
    }
    size_t i = cursor;
    while (i > 0 && cursor - i < EMOJI_MAX_NAME_BYTES && es_is_query_char(text.ptr[i - 1])) {
        i--;
    }
    if (i == 0 || text.ptr[i - 1] != ':') {
        return false;
    }
    size_t colon = i - 1;
    bool starts_word = colon == 0 || text.ptr[colon - 1] == ' ' || text.ptr[colon - 1] == '\n' ||
                       text.ptr[colon - 1] == '\t';
    if (!starts_word) {
        return false;
    }
    *out_start = colon;
    *out_query = str_make(text.ptr + i, cursor - i);
    return true;
}
