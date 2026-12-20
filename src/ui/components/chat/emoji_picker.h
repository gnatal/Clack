#ifndef CLACK_UI_COMPONENTS_EMOJI_PICKER_H
#define CLACK_UI_COMPONENTS_EMOJI_PICKER_H

#include "core/arena.h"
#include "ui/app/app.h"

#define EMOJI_PICKER_ID         "EmojiPicker"
#define EMOJI_PICKER_GRID_ID    "EmojiPickerGrid"
#define EMOJI_PICKER_TAB_ID     "PickerTab"
#define EMOJI_PICKER_ITEM_ID    "PickerItem"
#define EMOJI_PICKER_ADD_ID     "PickerAddEmote"

void emoji_picker_layout(const AppState *state, Arena *frame);

#endif
