#include "ui/components/input_bar.h"

#include <stdalign.h>

#include "ui/clay_util.h"
#include "ui/render.h"
#include "ui/theme.h"
#include "ui/view.h"

static StrSlice input_bar_placeholder(const AppState *state, Arena *frame) {
    if (state->conn_status == CONN_STATUS_SECURE) {
        StrSlice peer = app_peer_label(state);
        return ui_frame_format(frame, "Message %.*s", (int)peer.len, peer.ptr);
    }
    return str_from_cstr("Waiting for a peer... (you can type a draft)");
}

// The text line itself is a custom element so the renderer can place the
// caret exactly (Clay's word-based text layout trims spaces) and scroll long
// drafts horizontally.
static UiCustom *input_bar_custom(const AppState *state, Arena *frame) {
    UiCustom *custom = arena_alloc(frame, sizeof(UiCustom), alignof(UiCustom));
    if (custom == NULL) {
        return NULL;
    }
    custom->kind = UI_CUSTOM_INPUT_LINE;
    if (state->input.len == 0) {
        custom->data.input_line.text = input_bar_placeholder(state, frame);
        custom->data.input_line.cursor = 0;
        custom->data.input_line.is_placeholder = true;
    } else {
        custom->data.input_line.text = input_edit_text(&state->input);
        custom->data.input_line.cursor = state->input.cursor;
        custom->data.input_line.is_placeholder = false;
    }
    return custom;
}

void input_bar_layout(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("InputBar"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = CLAY_PADDING_ALL(THEME_PAD_M),
        },
        .backgroundColor = THEME_PANEL,
        .border = {.color = THEME_DIVIDER, .width = {.top = 1}},
    }) {
        CLAY({
            .id = CLAY_ID("InputBox"),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT)},
                .padding = {THEME_PAD_M, THEME_PAD_M, 0, 0},
            },
            .backgroundColor = THEME_INPUT_BG,
            .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        }) {
            UiCustom *custom = input_bar_custom(state, frame);
            if (custom != NULL) {
                CLAY({
                    .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
                    .custom = {.customData = custom},
                }) {}
            }
        }
    }
}
