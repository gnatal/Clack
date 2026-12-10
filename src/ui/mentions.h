#ifndef CLACK_UI_MENTIONS_H
#define CLACK_UI_MENTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

// @mentions and #channel links in message text (Part 15). Pure logic: no
// SDL, no AppState, so it is unit tested on its own (tests/unit/test_mentions.c).
//
// A token is a sigil ('@' or '#') at the start of the text or after a
// character that cannot be part of a name, followed by name characters
// ([A-Za-z0-9._-], the hub's user name alphabet). Trailing '.' and '-' are
// punctuation ("ping @ana."), and nothing inside `code` counts.

#define MENTION_MAX_SPANS 32u

typedef enum {
    MENTION_KIND_NAME,       // @name: a user or a user group (the caller resolves which).
    MENTION_KIND_HERE,       // @here: members who are online.
    MENTION_KIND_CHANNEL,    // @channel / @everyone: every member.
    MENTION_KIND_CHANNEL_LINK,  // #name.
} MentionKind;

typedef struct {
    MentionKind kind;
    size_t start;   // Byte offset of the sigil.
    size_t len;     // Sigil + name.
    StrSlice name;  // Without the sigil (points into the scanned text).
} MentionSpan;

// Fills up to `cap` spans in text order; returns how many.
size_t mention_scan(StrSlice text, MentionSpan *out, size_t cap);

// Who "me" is, for deciding whether a message mentions us.
typedef struct {
    StrSlice self_name;
    const StrSlice *group_names;  // Groups we belong to.
    size_t group_count;
    bool is_online;               // @here only reaches people who are around.
} MentionSelf;

typedef enum {
    MENTION_HIT_NONE      = 0,
    MENTION_HIT_DIRECT    = 1u << 0,  // @self_name.
    MENTION_HIT_GROUP     = 1u << 1,  // @a-group-we-are-in.
    MENTION_HIT_BROADCAST = 1u << 2,  // @channel, @everyone, or @here while online.
} MentionHit;

// MentionHit bits for `text`.
uint32_t mention_hits_self(StrSlice text, const MentionSelf *self);

// Autocomplete: when the cursor sits right after "@que" or "#que" (a token
// that started at a valid boundary), reports the sigil, where the token
// starts, and the query typed so far (may be empty).
bool mention_query_at(StrSlice text, size_t cursor, char *out_sigil, size_t *out_start, StrSlice *out_query);

// Ranks `candidate` for `query` (ASCII case-insensitive): -1 = no match,
// higher = better. Exact > prefix > word-start subsequence > subsequence;
// shorter candidates win ties.
int32_t mention_fuzzy_score(StrSlice query, StrSlice candidate);

#endif
