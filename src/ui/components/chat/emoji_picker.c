#include "ui/components/chat/emoji_picker.h"

#include <stdalign.h>

#include "core/emoji_data.h"
#include "ui/render/clay_util.h"
#include "ui/components/widgets/icon.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/chat/thread_panel.h"
#include "ui/render/rich_view.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define PICKER_W        372.0f
#define PICKER_H        380.0f
#define PICKER_COLUMNS  9u
#define PICKER_CELL     36.0f
#define PICKER_GLYPH    26.0f
#define PICKER_TAB      32.0f
#define PICKER_TAB_GLYPH 20.0f

static uint32_t emoji_picker_first_of(EmojiCategory category) {
    for (size_t i = 0; i < emoji_count(); i++) {
        if (emoji_at(i)->category == category) {
            return (uint32_t)i;
        }
    }
    return 0;
}

static Clay_TextElementConfig *emoji_picker_small(Clay_Color color) {
    return CLAY_TEXT_CONFIG({.fontId = FONT_ID_SMALL, .fontSize = FONT_SIZE_SMALL, .textColor = color,
                             .wrapMode = CLAY_TEXT_WRAP_NONE});
}

static void emoji_picker_tab(const AppState *state, uint32_t category, Arena *frame) {
    bool is_active = state->picker_category == category;
    Clay_ElementId tab_id = CLAY_IDI(EMOJI_PICKER_TAB_ID, category);
    CLAY({
        .id = tab_id,
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(PICKER_TAB), CLAY_SIZING_FIXED(PICKER_TAB)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = is_active ? THEME_ROW_ACTIVE : (Clay_PointerOver(tab_id) ? THEME_ROW_HOVER : THEME_MODAL),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        if (category < EMOJI_CAT_COUNT) {
            uint32_t icon = emoji_picker_first_of((EmojiCategory)category);
            rich_view_glyph_item(state, false, icon, PICKER_TAB_GLYPH, frame);
        } else if (category == EMOJI_CAT_COUNT) {
            CLAY_TEXT(CLAY_STRING("+:"), emoji_picker_small(is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT));
        } else {
            CLAY_TEXT(CLAY_STRING("GIF"), emoji_picker_small(is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT));
        }
    }
}

static void emoji_picker_cell(const AppState *state, bool is_custom, uint32_t index, Arena *frame) {
    uint32_t item = is_custom ? (index | UI_PICK_ITEM_CUSTOM_BIT) : index;
    Clay_ElementId cell_id = CLAY_IDI(EMOJI_PICKER_ITEM_ID, item);
    CLAY({
        .id = cell_id,
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(PICKER_CELL), CLAY_SIZING_FIXED(PICKER_CELL)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_PointerOver(cell_id) ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        rich_view_glyph_item(state, is_custom, index, PICKER_GLYPH, frame);
    }
}

static void emoji_picker_grid_rows(const AppState *state, bool is_custom, const uint32_t *indices, size_t count,
                                   Arena *frame) {
    for (size_t row = 0; row < count; row += PICKER_COLUMNS) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {
            for (size_t i = row; i < count && i < row + PICKER_COLUMNS; i++) {
                emoji_picker_cell(state, is_custom, indices[i], frame);
            }
        }
    }
}

static void emoji_picker_standard(const AppState *state, EmojiCategory category, Arena *frame) {
    uint32_t *indices = arena_alloc_array(frame, emoji_count(), sizeof(uint32_t), alignof(uint32_t));
    if (indices == NULL) {
        return;
    }
    size_t count = 0;
    for (size_t i = 0; i < emoji_count(); i++) {
        if (emoji_at(i)->category == category) {
            indices[count++] = (uint32_t)i;
        }
    }
    emoji_picker_grid_rows(state, false, indices, count, frame);
}

static void emoji_picker_add_button(Arena *frame) {
    Clay_ElementId add_id = CLAY_ID(EMOJI_PICKER_ADD_ID);
    bool hovered = Clay_PointerOver(add_id);
    CLAY({
        .id = add_id,
        .layout = {.padding = {8, 8, 5, 5}, .childGap = 6,
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = hovered ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(UI_ICON_PLUS, 14.0f, hovered ? THEME_TEXT : THEME_TEXT_DIM, frame);
        CLAY_TEXT(CLAY_STRING("Add emote..."), emoji_picker_small(THEME_TEXT));
    }
}

static void emoji_picker_custom(const AppState *state, Arena *frame) {
    size_t count = state->emotes.count;
    uint32_t *indices = arena_alloc_array(frame, (count > 0) ? count : 1u, sizeof(uint32_t), alignof(uint32_t));
    if (indices == NULL) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        indices[i] = (uint32_t)i;
    }
    if (count == 0) {
        CLAY_TEXT(CLAY_STRING("No custom emotes on this server yet."), emoji_picker_small(THEME_TEXT_DIM));
    }
    emoji_picker_grid_rows(state, true, indices, count, frame);
    CLAY({.layout = {.padding = {0, 0, 8, 4}}}) {
        emoji_picker_add_button(frame);
    }
}

static void emoji_picker_title(const AppState *state, Arena *frame) {
    StrSlice category = (state->picker_category < EMOJI_CAT_COUNT)
                            ? str_from_cstr(emoji_category_label((EmojiCategory)state->picker_category))
                            : str_from_cstr("Custom");
    StrSlice text = ui_frame_format(frame, "%s%.*s", (state->picker_message_id != 0) ? "React: " : "",
                                    (int)category.len, category.ptr);
    CLAY_TEXT(clay_str(text), emoji_picker_small(THEME_TEXT_DIM));
}

static void emoji_picker_panel(const AppState *state, Arena *frame) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 2}}) {
        uint32_t max_cat = state->gif_picker_enabled ? (EMOJI_CAT_COUNT + 1u) : EMOJI_CAT_COUNT;
        for (uint32_t c = 0; c <= max_cat; c++) {
            emoji_picker_tab(state, c, frame);
        }
    }
    emoji_picker_title(state, frame);
    CLAY({
        .id = CLAY_ID(EMOJI_PICKER_GRID_ID),
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM},
        .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
    }) {
        if (state->picker_category < EMOJI_CAT_COUNT) {
            emoji_picker_standard(state, (EmojiCategory)state->picker_category, frame);
        } else if (state->picker_category == EMOJI_CAT_COUNT) {
            emoji_picker_custom(state, frame);
        } else {
            CLAY_TEXT(CLAY_STRING("Self-hosted GIF library (opt-in enabled)."),
                      emoji_picker_small(THEME_TEXT_DIM));
        }
    }
}

void emoji_picker_layout(const AppState *state, Arena *frame) {
    if (!state->is_picker_open || state->modal != MODAL_NONE) {
        return;
    }
    bool in_thread = state->picker_in_thread && state->thread.is_open;
    Clay_ElementId anchor = in_thread ? Clay_GetElementId(CLAY_STRING(THREAD_PANEL_COMPOSER_ID))
                                      : Clay_GetElementId(CLAY_STRING(INPUT_BAR_ID));
    CLAY({
        .id = CLAY_ID(EMOJI_PICKER_ID),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(PICKER_W), CLAY_SIZING_FIXED(PICKER_H)},
            .padding = CLAY_PADDING_ALL(8),
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 6,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {
            .attachTo = CLAY_ATTACH_TO_ELEMENT_WITH_ID,
            .parentId = anchor.id,
            .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM, .parent = CLAY_ATTACH_POINT_RIGHT_TOP},
            .offset = {in_thread ? -THEME_PAD_S : -THEME_PAD_L, 0},
            .zIndex = 6,
        },
    }) {
        emoji_picker_panel(state, frame);
    }
}
