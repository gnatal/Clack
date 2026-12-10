#ifndef CLACK_UI_COMPONENTS_INPUT_BAR_H
#define CLACK_UI_COMPONENTS_INPUT_BAR_H

#include <stdbool.h>

#include "core/arena.h"
#include "ui/app.h"
#include "ui/render.h"

#define INPUT_BAR_ATTACH_ID        "AttachButton"
#define INPUT_BAR_EMOJI_ID         "EmojiButton"
#define INPUT_BAR_FORMAT_TOGGLE_ID "FormatToggle"
#define INPUT_BAR_MENTION_ID       "InputMentionBtn"
#define INPUT_BAR_VIDEO_ID         "InputVideoBtn"
#define INPUT_BAR_MIC_ID           "InputMicBtn"
#define INPUT_BAR_CODE_ID          "InputCodeBtn"
#define INPUT_BAR_FORMAT_BTN_ID    "FormatBtn"     // CLAY_IDI(.., InputFormatKind)
#define INPUT_BAR_EDIT_CANCEL_ID   "EditCancelBtn"
#define INPUT_BAR_SUGGESTION_ID    "Suggestion"    // CLAY_IDI(.., index)
#define INPUT_BAR_SEND_ID               "InputSendBtn"
#define INPUT_BAR_SEND_LATER_ID         "InputSendLaterBtn"     // Part 14B: chevron dropdown.
#define INPUT_BAR_SEND_LATER_PRESET_ID  "InputSendLaterPreset"  // CLAY_IDI(.., 0..3)
#define INPUT_BAR_SNIPPET_ID            "InputSnippetBtn"       // Part 14B: Create Snippet modal.
#define INPUT_BAR_STAGE_REMOVE_ID       "InputStageRemove"      // CLAY_IDI(.., index)
#define INPUT_BAR_ID               "InputBar"
#define INPUT_BAR_FIELD_ID         "InputField"    // CLAY_IDI(.., InputFieldIndex): the padded box.
#define INPUT_BAR_TEXT_ID          "InputText"     // CLAY_IDI(.., InputFieldIndex): the text box.

// Every field is laid out while a dialog or thread panel is open, so their ids
// differ: dialog field i is INPUT_FIELD_MODAL + i (see app_focus_field).
typedef enum {
    INPUT_FIELD_COMPOSER = 0,
    INPUT_FIELD_THREAD = 1,
    INPUT_FIELD_MODAL = 2,
} InputFieldIndex;

// Multi-line message composer with collapsible formatting toolbar and edit banner.
void input_bar_layout(const AppState *state, Arena *frame);

// Shared composer widgets reused by both the main composer and thread panel.
Clay_Color input_bar_card_border(bool has_focus);
void input_bar_format_bar(const char *btn_id, bool show_hint);
void input_bar_staged_tray(const AppAttachmentTray *tray, const char *remove_btn_id, float max_width,
                           Arena *frame);
void input_bar_transfers_for(const AppState *state, uint64_t parent_id, Arena *frame);
void input_bar_send_button(const char *id, bool has_content, Arena *frame);
void input_bar_attach_button(const char *id, bool is_active, Arena *frame);
void input_bar_icon_tool(const char *id, UiIconKind kind, float icon_size, bool is_active,
                         bool is_alert, Arena *frame);
void input_bar_text_tool(const char *id, Clay_String label, bool is_active);

// Embedded multi-line field rendered inside a Slack-style composer card (no own border/fill).
void input_bar_embedded_field(const AppState *state, const InputEdit *edit, StrSlice placeholder,
                              bool has_focus, InputFieldIndex field, Arena *frame);

// Standalone text field (modals, welcome screen): a custom element the renderer
// draws with a caret. When `edit->multiline` is true the box grows with line
// count up to a fixed cap and scrolls vertically.
void input_bar_field(const AppState *state, const InputEdit *edit, StrSlice placeholder, bool has_focus,
                     InputFieldIndex field, bool is_secret, Arena *frame);

#endif
