#include "ui/components/settings/settings_internal.h"

#include <string.h>

#include "core/i18n.h"

static void settings_swatch_dot(Clay_Color c) {
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_FIXED(12), CLAY_SIZING_FIXED(12)}},
        .backgroundColor = c,
        .cornerRadius = CLAY_CORNER_RADIUS(3),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {}
}

static void settings_theme_card(const char *id_prefix, uint32_t index, const UiTheme *theme,
                                bool is_active) {
    Clay_ElementId eid = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(id_prefix)), index);
    bool hovered = Clay_PointerOver(eid);
    Clay_Color bg = is_active ? THEME_ROW_ACTIVE : (hovered ? THEME_ROW_HOVER : THEME_INPUT_BG);
    Clay_Color fg = is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT;
    Clay_Color dim = is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM;
    CLAY({
        .id = eid,
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {10, 10, 8, 8},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childGap = 6,
        },
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = is_active ? THEME_FOCUS_BORDER : THEME_DIVIDER,
                   .width = CLAY_BORDER_OUTSIDE(is_active ? 2 : 1)},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                         .childGap = 6}}) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
                CLAY_TEXT(clay_str(str_from_cstr(theme->name)), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = fg,
                    .wrapMode = CLAY_TEXT_WRAP_NONE,
                }));
            }
            CLAY_TEXT(clay_str(str_from_cstr(theme->is_light ? TR("Light") : TR("Dark"))), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = dim,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
        }
        CLAY({.layout = {.childGap = 4, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            settings_swatch_dot(theme->bg);
            settings_swatch_dot(theme->sidebar);
            settings_swatch_dot(theme->button);
            settings_swatch_dot(theme->syntax.keyword);
            settings_swatch_dot(theme->syntax.string);
            settings_swatch_dot(theme->syntax.function);
        }
    }
}

static void settings_theme_cell(const char *id_prefix, const UiTheme *customs, size_t index) {
    const UiTheme *active = ui_theme_active();
    bool is_custom = customs != NULL;
    const UiTheme *theme = is_custom ? &customs[index] : ui_theme_preset_at(index);
    bool is_active = active->is_custom == is_custom && strcmp(active->id, theme->id) == 0;
    settings_theme_card(id_prefix, (uint32_t)index, theme, is_active);
}

static void settings_theme_grid(const char *id_prefix, const UiTheme *customs, size_t count) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 6}}) {
        for (size_t i = 0; i < count; i += 2) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
                settings_theme_cell(id_prefix, customs, i);
                if (i + 1 < count) {
                    settings_theme_cell(id_prefix, customs, i + 1);
                } else {
                    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
                }
            }
        }
    }
}

static void settings_syntax_tok(const char *text, Clay_Color color) {
    CLAY_TEXT(clay_str(str_from_cstr(text)), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    }));
}

static void settings_syntax_preview(void) {
    const UiSyntaxColors *syn = &ui_theme_active()->syntax;
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {10, 10, 8, 8},
            .childGap = 3,
        },
        .backgroundColor = THEME_CODE_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        settings_syntax_tok("// VS Code syntax preview", syn->comment);
        CLAY({.layout = {.childGap = 0}}) {
            settings_syntax_tok("static ", syn->keyword);
            settings_syntax_tok("ErrCode ", syn->type);
            settings_syntax_tok("send_msg", syn->function);
            settings_syntax_tok("(", syn->operator_tok);
            settings_syntax_tok("int ", syn->keyword);
            settings_syntax_tok("n", syn->variable);
            settings_syntax_tok(") { ", syn->operator_tok);
            settings_syntax_tok("return ", syn->keyword);
            settings_syntax_tok("n == ", syn->variable);
            settings_syntax_tok("42", syn->number);
            settings_syntax_tok(" ? ", syn->operator_tok);
            settings_syntax_tok("\"ok\"", syn->string);
            settings_syntax_tok(" : NULL; }", syn->operator_tok);
        }
    }
}

void settings_tab_appearance(const AppState *state, Arena *frame) {
    settings_heading(TR("VS Code Color Themes"));
    settings_small(str_from_cstr(TR("Pick a built-in VS Code preset or import any VS Code "
                                    "*-color-theme.json file.")),
                   THEME_TEXT_DIM);
    settings_theme_grid(SETTINGS_THEME_PRESET_ID, NULL, ui_theme_preset_count());
    if (state->custom_theme_count > 0) {
        settings_small(str_from_cstr(TR("Imported VS Code themes")), THEME_TEXT_DIM);
        settings_theme_grid(SETTINGS_THEME_CUSTOM_ID, state->custom_themes, state->custom_theme_count);
    }

    settings_syntax_preview();

    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .childGap = 8,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        settings_action(SETTINGS_THEME_IMPORT_ID, UI_ICON_PLUS,
                        str_from_cstr(TR("Import VS Code Theme (.json)...")), frame);
    }
    if (state->theme_import_error[0] != '\0') {
        settings_small(str_from_cstr(state->theme_import_error), THEME_STATUS_ERROR);
    }
}
