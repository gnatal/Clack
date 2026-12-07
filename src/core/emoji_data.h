#ifndef CLACK_CORE_EMOJI_DATA_H
#define CLACK_CORE_EMOJI_DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

// The standard emoji the picker offers, with their :shortcodes: (the
// Slack/GitHub names). Shared by the client (picker, autocomplete, rendering
// ":smile:" in text) and the hub, which only accepts reactions whose name is
// a shortcode from this table or a custom emote. Reactions are therefore a
// closed, validated vocabulary: no free-form Unicode in reaction keys.

// Shortcodes and custom emote names: 1-32 of [a-z0-9_+-].
#define EMOJI_MAX_NAME_BYTES 32u

typedef enum {
    EMOJI_CAT_SMILEYS,
    EMOJI_CAT_PEOPLE,
    EMOJI_CAT_NATURE,
    EMOJI_CAT_FOOD,
    EMOJI_CAT_ACTIVITY,
    EMOJI_CAT_TRAVEL,
    EMOJI_CAT_OBJECTS,
    EMOJI_CAT_SYMBOLS,
    EMOJI_CAT_FLAGS,
    EMOJI_CAT_COUNT,
} EmojiCategory;

typedef struct {
    const char *name;   // Shortcode without colons, e.g. "smile".
    const char *utf8;   // One grapheme cluster, e.g. U+1F604.
    EmojiCategory category;
} EmojiInfo;

// Table order is picker order (by category).
size_t emoji_count(void);
const EmojiInfo *emoji_at(size_t index);
// Index of a shortcode, or -1. `name` without colons.
int32_t emoji_find(StrSlice name);
// "Smileys", "People", ...
const char *emoji_category_label(EmojiCategory category);

// 1-32 bytes of [a-z0-9_+-].
bool emoji_name_is_valid(StrSlice name);

// --- Custom emotes (server-wide images used like emoji) --------------------

// Upload limits, enforced by the client before sending, by the hub when the
// emote is registered, and again by the decoder (media/decode.c) because a
// hostile hub could still serve anything.
#define EMOTE_MAX_BYTES  (256u * 1024u)
#define EMOTE_MAX_SIDE   128u   // Source width/height cap, in pixels.
#define EMOTE_MAX_FRAMES 64u    // Animated emotes: frame-count cap.
#define EMOTE_MAX_COUNT  512u   // Emotes per hub.
// What a person may *pick* when adding an emote: the client scales it down
// and re-encodes it to fit the limits above before uploading.
#define EMOTE_MAX_SOURCE_BYTES  (1024u * 1024u)
#define EMOTE_MAX_SOURCE_SIDE   4096u
#define EMOTE_MAX_SOURCE_FRAMES 1024u
// Frames are decoded down to this size for display (inline ~20pt and jumbo
// 32pt emoji at 2x density).
#define EMOTE_DISPLAY_PX 64u

// A valid shortcode that is not a standard emoji name, so ":name:" and
// reactions are never ambiguous.
bool emote_name_is_valid(StrSlice name);

#endif
