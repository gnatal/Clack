#ifndef CLACK_UI_COMPONENTS_INPUT_BAR_H
#define CLACK_UI_COMPONENTS_INPUT_BAR_H

#include <stdbool.h>

#include "core/arena.h"
#include "ui/app.h"

#define INPUT_BAR_ATTACH_ID       "AttachButton"
#define INPUT_BAR_EMOJI_ID        "EmojiButton"
#define INPUT_BAR_SUGGESTION_ID   "Suggestion"  // CLAY_IDI(.., index)
#define INPUT_BAR_ID              "InputBar"
#define INPUT_BAR_FIELD_ID        "InputField"  // CLAY_IDI(.., InputFieldIndex): the padded box.
#define INPUT_BAR_TEXT_ID         "InputText"   // CLAY_IDI(.., InputFieldIndex): the text line.

// Every field is laid out while a dialog is open, so their ids differ:
// dialog field i is INPUT_FIELD_MODAL + i (see app_focus_field).
typedef enum {
    INPUT_FIELD_COMPOSER = 0,
    INPUT_FIELD_MODAL = 1,
} InputFieldIndex;

// Single-line message composer with a caret (drawn as a custom element).
void input_bar_layout(const AppState *state, Arena *frame);

// One text field (composer or modal): a custom element the renderer draws
// with a caret. The text line is custom because Clay's word-based layout
// trims spaces and cannot place a caret. A secret field shows one bullet per
// character and never lays out the text itself.
void input_bar_field(const AppState *state, const InputEdit *edit, StrSlice placeholder, bool has_focus,
                     InputFieldIndex field, bool is_secret, Arena *frame);

#endif
