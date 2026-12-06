#include "ui/components/input_bar.h"

#include <stdalign.h>

#include "ui/clay_util.h"
#include "ui/render.h"
#include "ui/theme.h"
#include "ui/view.h"

void input_bar_field(const InputEdit *edit, StrSlice placeholder, bool has_focus, Arena *frame) {
    UiCustom *custom = arena_alloc(frame, sizeof(UiCustom), alignof(UiCustom));
    if (custom == NULL) {
        return;
    }
    custom->kind = UI_CUSTOM_INPUT_LINE;
    custom->data.input_line.has_focus = has_focus;
    if (edit->len == 0) {
        custom->data.input_line.text = placeholder;
        custom->data.input_line.cursor = 0;
        custom->data.input_line.is_placeholder = true;
    } else {
        custom->data.input_line.text = input_edit_text(edit);
        custom->data.input_line.cursor = edit->cursor;
        custom->data.input_line.is_placeholder = false;
    }
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT)},
            .padding = {THEME_PAD_M, THEME_PAD_M, 0, 0},
        },
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
    }) {
        CLAY({
            .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
            .custom = {.customData = custom},
        }) {}
    }
}

static StrSlice input_bar_placeholder(const AppState *state, Arena *frame) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return str_from_cstr("No channel selected");
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        return ui_frame_format(frame, "Message #%s (offline: drafts are kept)", channel->name);
    }
    return ui_frame_format(frame, "Message #%s", channel->name);
}

void input_bar_layout(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("InputBar"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_S, THEME_PAD_L},
        },
        .backgroundColor = THEME_BG,
    }) {
        bool has_focus = state->modal == MODAL_NONE;
        input_bar_field(&state->input, input_bar_placeholder(state, frame), has_focus, frame);
    }
}
