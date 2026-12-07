#ifndef CLACK_UI_COMPONENTS_EMOJI_PICKER_H
#define CLACK_UI_COMPONENTS_EMOJI_PICKER_H

#include "core/arena.h"
#include "ui/app.h"

// Emoji picker popup (Part 4): category tabs, a scrolling grid of emoji, and
// a "Custom" tab with the hub's emotes and an "Add emote" button. Inserts
// into the composer, or reacts to a message when opened from one.
#define EMOJI_PICKER_ID         "EmojiPicker"
#define EMOJI_PICKER_GRID_ID    "EmojiPickerGrid"
#define EMOJI_PICKER_TAB_ID     "PickerTab"   // CLAY_IDI(.., category)
#define EMOJI_PICKER_ITEM_ID    "PickerItem"  // CLAY_IDI(.., UI_PICK_ITEM_* encoding)
#define EMOJI_PICKER_ADD_ID     "PickerAddEmote"

// Must be declared inside the full-window root element (it floats).
void emoji_picker_layout(const AppState *state, Arena *frame);

#endif
