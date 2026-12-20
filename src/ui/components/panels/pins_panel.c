#include "ui/components/panels/pins_panel.h"

#include <time.h>

#include "core/i18n.h"
#include "ui/render/clay_util.h"
#include "ui/components/widgets/icon.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define PINS_PANEL_WIDTH 340.0f

static Clay_TextElementConfig *pins_small_text(Clay_Color color) {
    return CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    });
}

static StrSlice pins_format_time(Arena *frame, int64_t ts_ms) {
    time_t secs = (time_t)(ts_ms / 1000);
    struct tm local = {0};
    char *buf = arena_alloc(frame, 32, 1);
    if (buf == NULL || localtime_r(&secs, &local) == NULL) {
        return str_from_cstr("");
    }
    return str_make(buf, strftime(buf, 32, "%b %d, %H:%M", &local));
}

static void pins_action(Clay_ElementId id, UiIconKind icon, const char *label, bool is_danger, Arena *frame) {
    bool hovered = Clay_PointerOver(id);
    Clay_Color fg = is_danger ? (hovered ? THEME_TEXT_ON_ACCENT : THEME_STATUS_ERROR) : THEME_TEXT;
    Clay_Color bg = hovered ? (is_danger ? THEME_STATUS_ERROR : THEME_ROW_HOVER) : (Clay_Color){0};
    CLAY({
        .id = id,
        .layout = {.padding = {6, 6, 3, 3}, .childGap = 4,
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(5),
    }) {
        icon_view(icon, 13.0f, fg, frame);
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void pins_row(const AppPinRow *row, uint32_t index, Arena *frame) {
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {10, 10, 8, 8},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 4,
        },
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
            CLAY_TEXT(clay_str(str_from_cstr(row->author)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
            CLAY_TEXT(clay_str(pins_format_time(frame, row->sent_at_ms)), pins_small_text(THEME_TEXT_DIM));
        }
        CLAY_TEXT(clay_str(str_from_cstr(row->preview)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_WORDS,
        }));
        CLAY({.layout = {.childGap = 6}}) {
            pins_action(CLAY_IDI(PINS_PANEL_JUMP_ID, index), UI_ICON_FORWARD, "Jump", false, frame);
            pins_action(CLAY_IDI(PINS_PANEL_UNPIN_ID, index), UI_ICON_PIN, "Unpin", true, frame);
        }
    }
}

static void pins_header(const AppState *state, Arena *frame) {
    uint32_t count = pins_count_in(&state->prod.pins, state->active_channel_id);
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_HEADER_HEIGHT)},
            .padding = {THEME_PAD_M, THEME_PAD_M, 0, 0},
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2}}) {
            CLAY_TEXT(CLAY_STRING("Pinned messages"), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BOLD,
                .fontSize = FONT_SIZE_BODY,
                .textColor = THEME_TEXT,
            }));
            CLAY_TEXT(clay_str(ui_frame_format(frame, "%u of %u", (unsigned)count, (unsigned)PINS_MAX_PER_CHANNEL)),
                      pins_small_text(THEME_TEXT_DIM));
        }
        IconTool close_tool = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr("Close")};
        icon_tool(CLAY_ID(PINS_PANEL_CLOSE_ID), &close_tool, frame);
    }
}

void pins_panel_layout(const AppState *state, Arena *frame) {
    if (!state->prod.is_pins_open) {
        return;
    }
    CLAY({
        .id = CLAY_ID(PINS_PANEL_ID),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(PINS_PANEL_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_BG,
        .border = {.color = THEME_DIVIDER,
                   .width = i18n_active_is_rtl() ? (Clay_BorderWidth){.right = 1} : (Clay_BorderWidth){.left = 1}},
    }) {
        pins_header(state, frame);
        CLAY({
            .id = CLAY_ID("PinsPanelList"),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_M, THEME_PAD_M},
                .childGap = 8,
            },
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            if (state->prod.pin_row_count == 0) {
                const char *text = state->prod.is_pins_loading
                                       ? "Loading..."
                                       : "Nothing pinned yet. Hover a message and choose \"Pin\".";
                CLAY_TEXT(clay_str(str_from_cstr(text)), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT_DIM,
                    .wrapMode = CLAY_TEXT_WRAP_WORDS,
                }));
            }
            for (uint32_t i = 0; i < state->prod.pin_row_count; i++) {
                pins_row(&state->prod.pin_rows[i], i, frame);
            }
        }
    }
}
