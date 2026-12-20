#ifndef CLACK_UI_MENTIONS_H
#define CLACK_UI_MENTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

#define MENTION_MAX_SPANS 32u

typedef enum {
    MENTION_KIND_NAME,
    MENTION_KIND_HERE,
    MENTION_KIND_CHANNEL,
    MENTION_KIND_CHANNEL_LINK,
} MentionKind;

typedef struct {
    MentionKind kind;
    size_t start;
    size_t len;
    StrSlice name;
} MentionSpan;

size_t mention_scan(StrSlice text, MentionSpan *out, size_t cap);

typedef struct {
    StrSlice self_name;
    const StrSlice *group_names;
    size_t group_count;
    bool is_online;
} MentionSelf;

typedef enum {
    MENTION_HIT_NONE      = 0,
    MENTION_HIT_DIRECT    = 1u << 0,
    MENTION_HIT_GROUP     = 1u << 1,
    MENTION_HIT_BROADCAST = 1u << 2,
} MentionHit;

uint32_t mention_hits_self(StrSlice text, const MentionSelf *self);

bool mention_query_at(StrSlice text, size_t cursor, char *out_sigil, size_t *out_start, StrSlice *out_query);

int32_t mention_fuzzy_score(StrSlice query, StrSlice candidate);

#endif
