#include "ui/components/input_bar.h"

#include <stdalign.h>
#include <string.h>

#include "core/emoji_data.h"
#include "ui/clay_util.h"
#include "ui/render.h"
#include "ui/rich_view.h"
#include "ui/theme.h"
#include "ui/view.h"

#define INPUT_BAR_MAX_HEIGHT 150.0f
#define INPUT_BAR_VPAD       8.0f

// ===========================================================================
// Masked fields (passwords): one bullet per code point
// ===========================================================================

#define INPUT_BAR_BULLET       "\xE2\x80\xA2"  // U+2022
#define INPUT_BAR_BULLET_BYTES 3u

static bool input_bar_is_lead_byte(char c) {
    return ((unsigned char)c & 0xC0u) != 0x80u;
}

// Code points of `text` that start before byte `offset`.
static size_t input_bar_code_points(StrSlice text, size_t offset) {
    size_t count = 0;
    for (size_t i = 0; i < offset && i < text.len; i++) {
        count += input_bar_is_lead_byte(text.ptr[i]) ? 1u : 0u;
    }
    return count;
}

// Byte offset in `text` of code point number `index` (len when past the end).
static size_t input_bar_byte_offset(StrSlice text, size_t index) {
    size_t seen = 0;
    for (size_t i = 0; i < text.len; i++) {
        if (input_bar_is_lead_byte(text.ptr[i])) {
            if (seen == index) {
                return i;
            }
            seen++;
        }
    }
    return text.len;
}

// Bullets standing in for `text`; its secret bytes are never laid out.
static StrSlice input_bar_mask(StrSlice text, Arena *frame) {
    size_t count = input_bar_code_points(text, text.len);  // <= INPUT_EDIT_MAX_BYTES.
    char *buf = arena_alloc(frame, count * INPUT_BAR_BULLET_BYTES + 1u, 1);
    if (buf == NULL) {
        return (StrSlice){0};
    }
    for (size_t i = 0; i < count; i++) {
        memcpy(&buf[i * INPUT_BAR_BULLET_BYTES], INPUT_BAR_BULLET, INPUT_BAR_BULLET_BYTES);
    }
    buf[count * INPUT_BAR_BULLET_BYTES] = '\0';
    return str_make(buf, count * INPUT_BAR_BULLET_BYTES);
}

// What a field shows and where its caret and selection are, in shown bytes.
typedef struct {
    StrSlice text;
    size_t cursor;
    size_t sel_start;
    size_t sel_end;
} InputBarShown;

static InputBarShown input_bar_shown(const InputEdit *edit, bool is_secret, Arena *frame) {
    InputBarShown shown = {.text = input_edit_text(edit), .cursor = edit->cursor};
    input_edit_selection(edit, &shown.sel_start, &shown.sel_end);
    if (!is_secret) {
        return shown;
    }
    StrSlice real = shown.text;
    shown.text = input_bar_mask(real, frame);
    shown.cursor = input_bar_code_points(real, edit->cursor) * INPUT_BAR_BULLET_BYTES;
    shown.sel_start = input_bar_code_points(real, shown.sel_start) * INPUT_BAR_BULLET_BYTES;
    shown.sel_end = input_bar_code_points(real, shown.sel_end) * INPUT_BAR_BULLET_BYTES;
    return shown;
}

// ===========================================================================
// Fields
// ===========================================================================

void input_bar_field(const AppState *state, const InputEdit *edit, StrSlice placeholder, bool has_focus,
                     InputFieldIndex field, bool is_secret, Arena *frame) {
    UiCustom *custom = arena_alloc(frame, sizeof(UiCustom), alignof(UiCustom));
    if (custom == NULL) {
        return;
    }
    bool multiline = edit->multiline && !is_secret;
    *custom = (UiCustom){.kind = UI_CUSTOM_INPUT_LINE, .emotes = &state->emotes};
    custom->data.input_line.has_focus = has_focus;
    custom->data.input_line.multiline = multiline;
    InputBarShown shown = input_bar_shown(edit, is_secret, frame);

    float box_height = THEME_INPUT_HEIGHT;
    if (shown.text.len == 0) {
        custom->data.input_line.text = placeholder;
        custom->data.input_line.is_placeholder = true;
    } else {
        // Laid out as rich text so emoji show in color while typing; what
        // was typed (":name:" / Markdown syntax included) is shown verbatim.
        const RichLayout *layout = rich_view_layout(state, shown.text, RICH_NO_WRAP, false, frame);
        custom->data.input_line.text = shown.text;
        custom->data.input_line.layout = layout;
        if (layout != NULL) {
            RichStyle style = rich_view_style(state, false);
            float cx = 0.0f;
            float cy = 0.0f;
            rich_text_caret_pos(layout, shown.text, shown.cursor, &style, &cx, &cy);
            custom->data.input_line.caret_x = cx;
            custom->data.input_line.caret_y = cy;
            if (multiline) {
                float wanted = layout->height + 2.0f * INPUT_BAR_VPAD;
                if (wanted > box_height) {
                    box_height = (wanted < INPUT_BAR_MAX_HEIGHT) ? wanted : INPUT_BAR_MAX_HEIGHT;
                }
            }
        }
        custom->data.input_line.sel_start = shown.sel_start;
        custom->data.input_line.sel_end = shown.sel_end;
    }
    CLAY({
        .id = CLAY_IDI(INPUT_BAR_FIELD_ID, (uint32_t)field),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(box_height)},
            .padding = {THEME_PAD_M, THEME_PAD_M, 0, 0},
        },
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = has_focus ? THEME_FOCUS_BORDER : THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY({
            .id = CLAY_IDI(INPUT_BAR_TEXT_ID, (uint32_t)field),
            .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
            .custom = {.customData = custom},
        }) {}
    }
}

static StrSlice input_bar_placeholder(const AppState *state, Arena *frame) {
    if (state->editing_message_id != 0) {
        return str_from_cstr("Edit message... (Enter to save, Esc to cancel)");
    }
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return str_from_cstr("No channel selected");
    }
    StrSlice title = ui_channel_title(state, channel, frame);
    if (state->conn_status != CONN_STATUS_ONLINE) {
        return ui_frame_format(frame, "Message %.*s (offline: queued until reconnect)", (int)title.len,
                               title.ptr);
    }
    return ui_frame_format(frame, "Message %.*s (Shift+Enter for newline)", (int)title.len, title.ptr);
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
    bool lit = Clay_Hovered() || is_active;
    CLAY({
        .id = Clay_GetElementId(clay_str(str_from_cstr(id))),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT), CLAY_SIZING_FIXED(THEME_INPUT_HEIGHT)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = lit ? THEME_BUTTON_HOVER : THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY_TEXT(label, CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = lit ? THEME_TEXT_ON_ACCENT : THEME_TEXT,
        }));
    }
}

static void input_bar_format_toolbar(const AppState *state) {
    if (!state->show_format_toolbar) {
        return;
    }
    static const struct {
        const char *label;
        uint16_t font_id;
    } BUTTONS[INPUT_FMT_COUNT] = {
        {"B", FONT_ID_SMALL_BOLD},
        {"I", FONT_ID_ITALIC},
        {"S", FONT_ID_SMALL},
        {"<>", FONT_ID_MONO},
        {"{}", FONT_ID_MONO},
        {">", FONT_ID_SMALL_BOLD},
        {"* ", FONT_ID_SMALL_BOLD},
        {"1.", FONT_ID_SMALL_BOLD},
        {"Link", FONT_ID_SMALL},
    };
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .childGap = 4,
            .padding = {2, 2, 2, 2},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        for (uint32_t i = 0; i < (uint32_t)INPUT_FMT_COUNT; i++) {
            bool hovered = Clay_Hovered();
            CLAY({
                .id = CLAY_IDI(INPUT_BAR_FORMAT_BTN_ID, i),
                .layout = {
                    .padding = {8, 8, 4, 4},
                    .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = hovered ? THEME_BUTTON_HOVER : THEME_BUTTON_QUIET,
                .cornerRadius = CLAY_CORNER_RADIUS(4),
                .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
            }) {
                CLAY_TEXT(clay_str(str_from_cstr(BUTTONS[i].label)), CLAY_TEXT_CONFIG({
                    .fontId = BUTTONS[i].font_id,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = hovered ? THEME_TEXT_ON_ACCENT : THEME_TEXT,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
            }
        }
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        CLAY_TEXT(CLAY_STRING("Cmd/Ctrl+B/I  Shift+X/C/K"), input_bar_small_text(THEME_TEXT_DIM));
    }
}

static void input_bar_edit_banner(const AppState *state) {
    if (state->editing_message_id == 0) {
        return;
    }
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_S, THEME_PAD_S, 4, 4},
            .childGap = THEME_PAD_S,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = THEME_ROW_HOVER,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_FOCUS_BORDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY_TEXT(CLAY_STRING("Editing message (Enter to save, Esc to cancel)"),
                  input_bar_small_text(THEME_TEXT));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        CLAY({
            .id = CLAY_ID(INPUT_BAR_EDIT_CANCEL_ID),
            .layout = {.padding = {8, 8, 2, 2}},
            .backgroundColor = Clay_Hovered() ? THEME_BUTTON_HOVER : THEME_BUTTON_QUIET,
            .cornerRadius = CLAY_CORNER_RADIUS(4),
        }) {
            CLAY_TEXT(CLAY_STRING("Cancel"), input_bar_small_text(THEME_TEXT));
        }
    }
}

static void input_bar_suggestion(const AppState *state, const EmojiMatch *match, uint32_t index,
                                 bool is_selected, Arena *frame) {
    StrSlice name = match->is_custom ? str_from_cstr(state->emotes.items[match->index].name)
                                     : str_from_cstr(emoji_at(match->index)->name);
    bool highlighted = is_selected || Clay_Hovered();
    CLAY({
        .id = CLAY_IDI(INPUT_BAR_SUGGESTION_ID, index),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
            .padding = {8, 8, 0, 0},
            .childGap = 10,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = highlighted ? THEME_ROW_ACTIVE : THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        rich_view_glyph_item(state, match->is_custom, match->index, 20.0f, frame);
        CLAY_TEXT(clay_str(ui_frame_format(frame, ":%.*s:", (int)name.len, name.ptr)),
                  CLAY_TEXT_CONFIG({.fontId = FONT_ID_BODY, .fontSize = FONT_SIZE_BODY,
                                    .textColor = highlighted ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT}));
        if (match->is_custom) {
            CLAY_TEXT(CLAY_STRING("custom"),
                      input_bar_small_text(highlighted ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM));
        }
    }
}

// `:shortcode` suggestions, floating just above the main composer.
static void input_bar_autocomplete(const AppState *state, Arena *frame) {
    if (state->thread.is_open && state->thread.has_focus) {
        return;  // Thread panel shows autocomplete above its own composer.
    }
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
            .offset = {THEME_PAD_L + THEME_INPUT_HEIGHT * 3 + THEME_PAD_S * 3, 0},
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
        input_bar_edit_banner(state);
        input_bar_format_toolbar(state);
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                         .childGap = THEME_PAD_S,
                         .childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}}}) {
            input_bar_square_button(INPUT_BAR_ATTACH_ID, CLAY_STRING("+"), false);
            bool is_composer_picker = state->is_picker_open && state->picker_message_id == 0 &&
                                      !state->picker_in_thread;
            input_bar_square_button(INPUT_BAR_EMOJI_ID, CLAY_STRING(":)"), is_composer_picker);
            input_bar_square_button(INPUT_BAR_FORMAT_TOGGLE_ID, CLAY_STRING("Aa"),
                                    state->show_format_toolbar);
            bool has_focus = state->modal == MODAL_NONE && !state->thread.has_focus;
            input_bar_field(state, &state->input, input_bar_placeholder(state, frame), has_focus,
                            INPUT_FIELD_COMPOSER, false, frame);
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
    uint32_t index = app_focus_field(state);
    Clay_ElementData field = Clay_GetElementData(CLAY_IDI(INPUT_BAR_FIELD_ID, index));
    Clay_ElementData line = Clay_GetElementData(CLAY_IDI(INPUT_BAR_TEXT_ID, index));
    if (!field.found || !line.found || (!should_clamp && !input_bar_box_contains(field.boundingBox, x, y))) {
        return false;
    }
    const InputEdit *edit = app_focused_input_const(state);
    bool is_secret = state->modal != MODAL_NONE && app_modal_field_is_secret(state, state->modal_focus);
    InputBarShown shown = input_bar_shown(edit, is_secret, frame);
    const RichLayout *layout =
        (shown.text.len > 0) ? rich_view_layout(state, shown.text, RICH_NO_WRAP, false, frame) : NULL;
    if (layout == NULL) {
        *out_offset = (edit->len > 0) ? edit->cursor : 0u;  // Empty, or out of frame memory.
        return true;
    }
    // Undo horizontal (and vertical for multi-line) scroll exactly as the renderer applies it.
    RichStyle style = rich_view_style(state, false);
    float caret_x = 0.0f;
    float caret_y = 0.0f;
    rich_text_caret_pos(layout, shown.text, shown.cursor, &style, &caret_x, &caret_y);
    float scroll_x = render_input_scroll(caret_x, THEME_CURSOR_WIDTH, line.boundingBox.width);
    float local_x = x - line.boundingBox.x + scroll_x;
    float local_y = layout->height / 2.0f;
    if (edit->multiline && !is_secret) {
        float avail_h = line.boundingBox.height - 2.0f * INPUT_BAR_VPAD;
        if (avail_h < style.line_height) {
            avail_h = style.line_height;
        }
        float scroll_y = render_input_scroll_y(caret_y, style.line_height, avail_h);
        local_y = (y - (line.boundingBox.y + INPUT_BAR_VPAD)) + scroll_y;
        if (local_y < 0.0f) {
            local_y = 0.0f;
        }
    }
    size_t offset = rich_text_offset_at(layout, shown.text, local_x, local_y, &style);
    if (is_secret) {
        offset = input_bar_byte_offset(input_edit_text(edit), offset / INPUT_BAR_BULLET_BYTES);
    }
    *out_offset = offset;
    return true;
}
