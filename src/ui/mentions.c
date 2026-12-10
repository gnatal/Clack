#include "ui/mentions.h"

static bool mention_is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
           c == '-';
}

static char mention_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

// A sigil starts a token only at the start or after a non-name character
// (so "a@b.com" is an address, not a mention).
static bool mention_is_boundary(StrSlice text, size_t at) {
    return at == 0 || !mention_is_name_char(text.ptr[at - 1u]);
}

static bool mention_equals(StrSlice name, const char *word) {
    size_t i = 0;
    for (; word[i] != '\0'; i++) {
        if (i >= name.len || name.ptr[i] != word[i]) {
            return false;
        }
    }
    return i == name.len;
}

static MentionKind mention_kind_of(char sigil, StrSlice name) {
    if (sigil == '#') {
        return MENTION_KIND_CHANNEL_LINK;
    }
    if (mention_equals(name, "here")) {
        return MENTION_KIND_HERE;
    }
    if (mention_equals(name, "channel") || mention_equals(name, "everyone")) {
        return MENTION_KIND_CHANNEL;
    }
    return MENTION_KIND_NAME;
}

// Length of the name after a sigil at `at`, trailing punctuation dropped.
static size_t mention_name_len(StrSlice text, size_t at) {
    size_t end = at + 1u;
    while (end < text.len && mention_is_name_char(text.ptr[end])) {
        end++;
    }
    while (end > at + 1u && (text.ptr[end - 1u] == '.' || text.ptr[end - 1u] == '-')) {
        end--;
    }
    return end - (at + 1u);
}

size_t mention_scan(StrSlice text, MentionSpan *out, size_t cap) {
    if (text.ptr == NULL || out == NULL) {
        return 0;
    }
    size_t count = 0;
    bool is_in_code = false;
    for (size_t i = 0; i < text.len && count < cap; i++) {
        char c = text.ptr[i];
        if (c == '`') {
            is_in_code = !is_in_code;
            continue;
        }
        if (is_in_code || (c != '@' && c != '#') || !mention_is_boundary(text, i)) {
            continue;
        }
        size_t name_len = mention_name_len(text, i);
        if (name_len == 0 || name_len > 32u) {
            continue;
        }
        MentionSpan span = {0};
        span.start = i;
        span.len = name_len + 1u;
        span.name = str_make(text.ptr + i + 1u, name_len);
        span.kind = mention_kind_of(c, span.name);
        out[count++] = span;
        i += name_len;
    }
    return count;
}

static bool mention_name_is_group(StrSlice name, const MentionSelf *self) {
    for (size_t g = 0; g < self->group_count; g++) {
        if (str_equals(name, self->group_names[g])) {
            return true;
        }
    }
    return false;
}

uint32_t mention_hits_self(StrSlice text, const MentionSelf *self) {
    if (self == NULL) {
        return MENTION_HIT_NONE;
    }
    MentionSpan spans[MENTION_MAX_SPANS];
    size_t count = mention_scan(text, spans, MENTION_MAX_SPANS);
    uint32_t hits = MENTION_HIT_NONE;
    for (size_t i = 0; i < count; i++) {
        switch (spans[i].kind) {
        case MENTION_KIND_NAME:
            if (self->self_name.len > 0 && str_equals(spans[i].name, self->self_name)) {
                hits |= MENTION_HIT_DIRECT;
            } else if (mention_name_is_group(spans[i].name, self)) {
                hits |= MENTION_HIT_GROUP;
            }
            break;
        case MENTION_KIND_HERE:
            if (self->is_online) {
                hits |= MENTION_HIT_BROADCAST;
            }
            break;
        case MENTION_KIND_CHANNEL:
            hits |= MENTION_HIT_BROADCAST;
            break;
        case MENTION_KIND_CHANNEL_LINK:
            break;
        }
    }
    return hits;
}

bool mention_query_at(StrSlice text, size_t cursor, char *out_sigil, size_t *out_start, StrSlice *out_query) {
    if (text.ptr == NULL || cursor > text.len || out_sigil == NULL || out_start == NULL || out_query == NULL) {
        return false;
    }
    size_t i = cursor;
    while (i > 0 && mention_is_name_char(text.ptr[i - 1u]) && cursor - i < 32u) {
        i--;
    }
    if (i == 0) {
        return false;
    }
    char sigil = text.ptr[i - 1u];
    if ((sigil != '@' && sigil != '#') || !mention_is_boundary(text, i - 1u)) {
        return false;
    }
    *out_sigil = sigil;
    *out_start = i - 1u;
    *out_query = str_make(text.ptr + i, cursor - i);
    return true;
}

// Subsequence match; *out_word_starts counts matches on a word start.
static bool mention_subsequence(StrSlice query, StrSlice candidate, uint32_t *out_word_starts) {
    size_t q = 0;
    uint32_t word_starts = 0;
    for (size_t c = 0; c < candidate.len && q < query.len; c++) {
        if (mention_lower(candidate.ptr[c]) != mention_lower(query.ptr[q])) {
            continue;
        }
        bool is_word_start = c == 0 || candidate.ptr[c - 1u] == '.' || candidate.ptr[c - 1u] == '_' ||
                             candidate.ptr[c - 1u] == '-' || candidate.ptr[c - 1u] == ' ';
        word_starts += is_word_start ? 1u : 0u;
        q++;
    }
    *out_word_starts = word_starts;
    return q == query.len;
}

int32_t mention_fuzzy_score(StrSlice query, StrSlice candidate) {
    if (candidate.ptr == NULL || candidate.len == 0 || candidate.len > 256u || query.len > candidate.len) {
        return -1;
    }
    int32_t length_penalty = (int32_t)candidate.len;
    if (query.len == 0) {
        return 100 - length_penalty;  // Everything matches; shortest first.
    }
    bool is_prefix = true;
    for (size_t i = 0; i < query.len; i++) {
        if (mention_lower(candidate.ptr[i]) != mention_lower(query.ptr[i])) {
            is_prefix = false;
            break;
        }
    }
    if (is_prefix) {
        return (query.len == candidate.len) ? 2000 : 1000 - length_penalty;
    }
    uint32_t word_starts = 0;
    if (!mention_subsequence(query, candidate, &word_starts)) {
        return -1;
    }
    return 300 + (int32_t)word_starts * 50 - length_penalty;
}
