#include "ui/components/settings/settings_internal.h"

void settings_small(StrSlice text, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

void settings_heading(const char *text) {
    CLAY_TEXT(clay_str(str_from_cstr(text)), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_BOLD,
        .fontSize = FONT_SIZE_BODY,
        .textColor = THEME_TEXT,
    }));
}

void settings_action_id(Clay_ElementId eid, UiIconKind icon, StrSlice label, Arena *frame) {
    bool hovered = Clay_PointerOver(eid);
    Clay_Color fg = hovered ? THEME_TEXT : THEME_TEXT_DIM;
    CLAY({
        .id = eid,
        .layout = {.padding = {8, 8, 6, 6}, .childGap = 6,
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = hovered ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(icon, 14.0f, fg, frame);
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

void settings_action(const char *id, UiIconKind icon, StrSlice label, Arena *frame) {
    settings_action_id(Clay_GetElementId(clay_str(str_from_cstr(id))), icon, label, frame);
}

void settings_choice_button(const char *id_prefix, uint32_t index, const char *label,
                            bool is_selected) {
    Clay_ElementId eid = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(id_prefix)), index);
    bool hovered = Clay_PointerOver(eid);
    Clay_Color bg = is_selected ? THEME_ROW_ACTIVE : (hovered ? THEME_ROW_HOVER : (Clay_Color){0});
    Clay_Color fg = is_selected ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT;
    CLAY({
        .id = eid,
        .layout = {.padding = {10, 10, 6, 6}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = is_selected ? THEME_FOCUS_BORDER : THEME_DIVIDER,
                   .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

void settings_toggle(const SettingsToggle *toggle) {
    bool is_on = toggle->is_on;
    uint16_t pad_y = toggle->is_card ? 10 : 8;
    Clay_BorderElementConfig border = {0};
    if (toggle->is_card) {
        border = (Clay_BorderElementConfig){.color = is_on ? THEME_FOCUS_BORDER : THEME_DIVIDER,
                                            .width = CLAY_BORDER_OUTSIDE(1)};
    }
    CLAY({
        .id = toggle->id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {THEME_PAD_M, THEME_PAD_M, pad_y, pad_y},
                   .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .childGap = 3},
        .backgroundColor = Clay_PointerOver(toggle->id) ? THEME_ROW_HOVER
                                                        : (is_on ? THEME_ROW_ACTIVE : THEME_INPUT_BG),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = border,
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(is_on ? toggle->label_on : toggle->label_off)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_on ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
        }));
        if (toggle->hint != NULL) {
            settings_small(str_from_cstr(toggle->hint), is_on ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM);
        }
    }
}
