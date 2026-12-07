#include "ui/components/input_bar.h"

#include <stdalign.h>

#include "core/emoji_data.h"
#include "ui/clay_util.h"
#include "ui/render.h"
#include "ui/rich_view.h"
#include "ui/theme.h"
#include "ui/view.h"

void input_bar_field(const AppState *state, const InputEdit *edit, StrSlice placeholder, bool has_focus,
                     InputFieldIndex field, Arena *frame) {
    UiCustom *custom = arena_alloc(frame, sizeof(UiCustom), alignof(UiCustom));
    if (custom == NULL) {
        return;
    }
    *custom = (UiCustom){.kind = UI_CUSTOM_INPUT_LINE, .emotes = &state->emotes};
    custom->data.input_line.has_focus = has_focus;
    if (edit->len == 0) {
        custom->data.input_line.text = placeholder;
        custom->data.input_line.is_placeholder = true;
    } else {
        // Laid out as rich text so emoji show in color while typing; what
        // was typed (":name:" included) is shown as is.
        StrSlice text = input_edit_text(edit);
        const RichLayout *layout = rich_view_layout(state, text, RICH_NO_WRAP, false, frame);
        custom->data.input_line.text = text;
        custom->data.input_line.layout = layout;
        if (layout != NULL) {
            RichStyle style = rich_view_style(state, false);
            custom->data.input_line.caret_x = rich_text_caret_x(layout, text, edit->cursor, &style);
        }
        input_edit_selection(edit, &custom->data.input_line.sel_start, &custom->data.input_line.sel_end);
    }
    CLAY({
        .id = CLAY_IDI(INPUT_BAR_FIELD_ID, (uint32_t)field),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT)},
            .padding = {THEME_PAD_M, THEME_PAD_M, 0, 0},
        },
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
    }) {
        CLAY({
            .id = CLAY_IDI(INPUT_BAR_TEXT_ID, (uint32_t)field),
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

static void input_bar_square_button(const char *id, Clay_String label, bool is_active) {
    CLAY({
        .id = Clay_GetElementId(clay_str(str_from_cstr(id))),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT), CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = (Clay_Hovered() || is_active) ? THEME_BUTTON_HOVER : THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
    }) {
        CLAY_TEXT(label, CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
        }));
    }
}

static void input_bar_suggestion(const AppState *state, const EmojiMatch *match, uint32_t index,
                                 bool is_selected, Arena *frame) {
    StrSlice name = match->is_custom ? str_from_cstr(state->emotes.items[match->index].name)
                                     : str_from_cstr(emoji_at(match->index)->name);
    CLAY({
        .id = CLAY_IDI(INPUT_BAR_SUGGESTION_ID, index),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
            .padding = {8, 8, 0, 0},
            .childGap = 10,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = (is_selected || Clay_Hovered()) ? THEME_ROW_ACTIVE : THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        rich_view_glyph_item(state, match->is_custom, match->index, 20.0f, frame);
        CLAY_TEXT(clay_str(ui_frame_format(frame, ":%.*s:", (int)name.len, name.ptr)),
                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_BODY, .fontSize = FONT_SIZE_BODY, .textColor = THEME_TEXT}));
        if (match->is_custom) {
            CLAY_TEXT(CLAY_STRING("custom"), input_bar_small_text(THEME_TEXT_DIM));
        }
    }
}

// `:shortcode` suggestions, floating just above the composer.
static void input_bar_autocomplete(const AppState *state, Arena *frame) {
    EmojiMatch matches[APP_EMOJI_MAX_SUGGESTIONS];
    size_t count = app_emoji_suggestions(state, matches, APP_EMOJI_MAX_SUGGESTIONS, NULL);
    if (count == 0) {
        return;
    }
    uint32_t selected = (state->autocomplete_index < count) ? state->autocomplete_index : 0u;
    CLAY({
        .id = CLAY_ID("Autocomplete"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(320), CLAY_SIZING_FIT(0)},
            .padding = CLAY_PADDING_ALL(4),
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 2,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_LEFT_BOTTOM, .parent = CLAY_ATTACH_POINT_LEFT_TOP},
            .offset = {THEME_PAD_L + THEME_INPUT_HEIGHT * 2 + THEME_PAD_S * 2, 0},
            .zIndex = 5,
        },
    }) {
        for (size_t i = 0; i < count; i++) {
            input_bar_suggestion(state, &matches[i], (uint32_t)i, i == selected, frame);
        }
    }
}

void input_bar_layout(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID(INPUT_BAR_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_S, THEME_PAD_L},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = THEME_PAD_S,
        },
        .backgroundColor = THEME_BG,
    }) {
        input_bar_autocomplete(state, frame);
        input_bar_transfers(state, frame);
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = THEME_PAD_S}}) {
            input_bar_square_button(INPUT_BAR_ATTACH_ID, CLAY_STRING("+"), false);
            bool is_composer_picker = state->is_picker_open && state->picker_message_id == 0;
            input_bar_square_button(INPUT_BAR_EMOJI_ID, CLAY_STRING(":)"), is_composer_picker);
            bool has_focus = state->modal == MODAL_NONE;
            input_bar_field(state, &state->input, input_bar_placeholder(state, frame), has_focus,
                            INPUT_FIELD_COMPOSER, frame);
        }
    }
}

// ===========================================================================
// Text hit testing (view.h)
// ===========================================================================

static bool input_bar_box_contains(Clay_BoundingBox box, float x, float y) {
    return x >= box.x && x < box.x + box.width && y >= box.y && y < box.y + box.height;
}

bool ui_input_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame,
                       size_t *out_offset) {
    bool is_modal = state->modal != MODAL_NONE;
    uint32_t index = is_modal ? (uint32_t)INPUT_FIELD_MODAL : (uint32_t)INPUT_FIELD_COMPOSER;
    Clay_ElementData field = Clay_GetElementData(CLAY_IDI(INPUT_BAR_FIELD_ID, index));
    Clay_ElementData line = Clay_GetElementData(CLAY_IDI(INPUT_BAR_TEXT_ID, index));
    if (!field.found || !line.found || (!should_clamp && !input_bar_box_contains(field.boundingBox, x, y))) {
        return false;
    }
    const InputEdit *edit = is_modal ? &state->modal_input : &state->input;
    StrSlice text = input_edit_text(edit);
    const RichLayout *layout = (edit->len > 0) ? rich_view_layout(state, text, RICH_NO_WRAP, false, frame) : NULL;
    if (layout == NULL) {
        *out_offset = (edit->len > 0) ? edit->cursor : 0u;  // Empty, or out of frame memory.
        return true;
    }
    // Undo the horizontal scroll exactly as the renderer applies it.
    RichStyle style = rich_view_style(state, false);
    float caret_x = rich_text_caret_x(layout, text, edit->cursor, &style);
    float scroll = render_input_scroll(caret_x, THEME_CURSOR_WIDTH, line.boundingBox.width);
    float local_x = x - line.boundingBox.x + scroll;
    *out_offset = rich_text_offset_at(layout, text, local_x, layout->height / 2.0f, &style);
    return true;
}
