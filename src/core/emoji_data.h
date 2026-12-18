#ifndef CLACK_CORE_EMOJI_DATA_H
#define CLACK_CORE_EMOJI_DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/str.h"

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
    const char *name;
    const char *utf8;
    EmojiCategory category;
} EmojiInfo;

size_t emoji_count(void);
const EmojiInfo *emoji_at(size_t index);
int32_t emoji_find(StrSlice name);
const char *emoji_category_label(EmojiCategory category);

bool emoji_name_is_valid(StrSlice name);

#define EMOTE_MAX_BYTES  (256u * 1024u)
#define EMOTE_MAX_SIDE   128u
#define EMOTE_MAX_FRAMES 64u
#define EMOTE_MAX_COUNT  512u
#define EMOTE_MAX_SOURCE_BYTES  (1024u * 1024u)
#define EMOTE_MAX_SOURCE_SIDE   4096u
#define EMOTE_MAX_SOURCE_FRAMES 1024u
#define EMOTE_DISPLAY_PX 64u

bool emote_name_is_valid(StrSlice name);

#endif
