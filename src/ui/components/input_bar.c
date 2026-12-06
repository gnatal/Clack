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

static Clay_TextElementConfig *input_bar_small_text(Clay_Color color) {
    return CLAY_TEXT_CONFIG({.fontId = FONT_ID_SMALL, .fontSize = FONT_SIZE_SMALL, .textColor = color});
}

// One line per file being sent: "Sending cat.png  45%" with a thin bar.
static void input_bar_upload_line(const AppUpload *up, Arena *frame) {
    uint64_t total = (up->total > 0) ? up->total : 1u;
    float fraction = (float)up->done / (float)total;
    fraction = (fraction > 1.0f) ? 1.0f : fraction;
    StrSlice text = ui_frame_format(frame, "Sending %s  %u%%", up->name, (unsigned)(fraction * 100.0f));
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 10,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY_TEXT(clay_str(text), input_bar_small_text(THEME_TEXT_DIM));
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(160), CLAY_SIZING_FIXED(4)}},
              .backgroundColor = THEME_DIVIDER, .cornerRadius = CLAY_CORNER_RADIUS(2)}) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(fraction), CLAY_SIZING_GROW(0)}},
                  .backgroundColor = THEME_ACCENT_SELF, .cornerRadius = CLAY_CORNER_RADIUS(2)}) {}
        }
    }
}

static void input_bar_transfers(const AppState *state, Arena *frame) {
    if (state->preparing_uploads > 0) {
        StrSlice text = ui_frame_format(frame, "Preparing %u file%s...", (unsigned)state->preparing_uploads,
                                        state->preparing_uploads == 1 ? "" : "s");
        CLAY_TEXT(clay_str(text), input_bar_small_text(THEME_TEXT_DIM));
    }
    for (size_t i = 0; i < APP_MAX_UPLOADS; i++) {
        if (state->uploads[i].is_active) {
            input_bar_upload_line(&state->uploads[i], frame);
        }
    }
}

static void input_bar_attach_button(void) {
    CLAY({
        .id = CLAY_ID(INPUT_BAR_ATTACH_ID),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT), CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_Hovered() ? THEME_BUTTON_HOVER : THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
    }) {
        CLAY_TEXT(CLAY_STRING("+"), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
        }));
    }
}

void input_bar_layout(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("InputBar"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_S, THEME_PAD_L},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = THEME_PAD_S,
        },
        .backgroundColor = THEME_BG,
    }) {
        input_bar_transfers(state, frame);
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = THEME_PAD_S}}) {
            input_bar_attach_button();
            bool has_focus = state->modal == MODAL_NONE;
            input_bar_field(&state->input, input_bar_placeholder(state, frame), has_focus, frame);
        }
    }
}
