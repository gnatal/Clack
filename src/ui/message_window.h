#ifndef CLACK_UI_MESSAGE_WINDOW_H
#define CLACK_UI_MESSAGE_WINDOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/arena.h"
#include "core/attachment.h"
#include "core/emoji_data.h"
#include "core/err.h"
#include "core/str.h"
#include "net/protocol.h"

// The loaded slice of the active channel: up to MW_CAPACITY consecutive
// messages, sorted by id, paged in and out of the local database as the user
// scrolls. Pure logic (no SDL), unit tested.
//
// Invariant: the window is a CONTIGUOUS range of the channel's history.
// has_older / has_newer say whether the database holds messages beyond either
// edge. A message that would land outside the range (and so leave a gap) is
// refused; it is in the database and will be paged in when scrolled to.
//
// Memory (the "View / Channel arena" tier): every string lives in one of two
// arenas sized for the exact worst case of MW_CAPACITY maximum-size messages.
// Trimming copies the survivors into the other arena and resets the old one,
// so dropping messages is one bulk reset, never per-message free().

#define MW_CAPACITY   1000u
#define MW_TRIM_CHUNK (MW_CAPACITY / 4u)
#define MW_MAX_MESSAGE_BYTES ((size_t)PROTO_MAX_TEXT_BYTES + 1u + PROTO_MAX_NAME_BYTES + 1u)
#define MW_ARENA_BYTES ((size_t)MW_CAPACITY * MW_MAX_MESSAGE_BYTES + 4096u)

// Distinct reaction names shown under one message (the hub enforces the same
// cap, HUB_MAX_REACTIONS_PER_MESSAGE).
#define MSG_MAX_REACTIONS 20u

typedef struct {
    char name[EMOJI_MAX_NAME_BYTES + 1];  // Shortcode or custom emote name.
    uint32_t count;
    bool is_mine;
} MsgReaction;

typedef struct {
    uint64_t id;
    uint64_t author_id;
    StrSlice author;  // In the window's arena.
    StrSlice body;    // In the window's arena.
    int64_t sent_at_ms;
    bool has_attachment;
    Attachment attachment;  // Value type: no arena needed.
    MsgReaction reactions[MSG_MAX_REACTIONS];  // In first-used order.
    uint32_t reaction_count;
    // Layout cache, filled in after the row is drawn. 0 = never measured.
    float height;
    float height_width;  // Feed width the height was measured at.
} ChatMessage;

typedef struct {
    Arena arenas[2];
    uint32_t active_arena;
    ChatMessage *items;  // MW_CAPACITY slots (heap).
    size_t count;
    uint64_t channel_id;
    bool has_older;
    bool has_newer;
} MessageWindow;

// Which end to drop from when the window is full.
typedef enum {
    MW_TRIM_OLDEST,  // Appending newer messages (user is at the bottom).
    MW_TRIM_NEWEST,  // Prepending older messages (user scrolled up).
} MwTrimSide;

typedef enum {
    MW_INSERTED,
    MW_DUPLICATE,     // Same id already present.
    MW_OUT_OF_RANGE,  // Would break contiguity; the database still has it.
    MW_FAILED,        // Invalid input or out of memory.
} MwInsertResult;

ErrCode mw_init(MessageWindow *window);
void mw_destroy(MessageWindow *window);
// Empties the window and points it at another channel.
void mw_reset(MessageWindow *window, uint64_t channel_id);

// Copies msg's strings. Layout fields start unmeasured.
MwInsertResult mw_insert(MessageWindow *window, const ChatMessage *msg, MwTrimSide trim_side);
// Index of `id`, or -1.
int64_t mw_find(const MessageWindow *window, uint64_t id);
uint64_t mw_first_id(const MessageWindow *window);  // 0 when empty.
uint64_t mw_last_id(const MessageWindow *window);   // 0 when empty.

// Reactions come from the database (store pages), never from counting live
// events, so a refresh replaces them. Both invalidate the row's height.
// Clears the reactions of every loaded message with first_id <= id <= last_id.
void mw_clear_reactions(MessageWindow *window, uint64_t first_id, uint64_t last_id);
// Appends one aggregated reaction to message `id` (ignored when the message
// is not loaded, the name is invalid or the message is at its cap).
void mw_add_reaction(MessageWindow *window, uint64_t id, StrSlice name, uint32_t count, bool is_mine);

#endif
