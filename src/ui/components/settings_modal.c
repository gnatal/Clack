#include "ui/components/settings_modal.h"

#include <string.h>

#include "core/i18n.h"
#include "ui/clay_util.h"
#include "ui/components/account_views.h"
#include "ui/components/avatar.h"
#include "ui/components/icon.h"
#include "ui/components/input_bar.h"
#include "ui/components/modals.h"
#include "ui/theme.h"
#include "ui/view.h"

#define SETTINGS_MODAL_WIDTH  768.0f
#define SETTINGS_MODAL_HEIGHT 612.0f
#define SETTINGS_NAV_WIDTH    178.0f

static const char *const SETTINGS_TAB_LABELS[SETTINGS_TAB_COUNT] = {
    "Appearance",
    "Display",
    "Profile",
    "Audio & Video",
    "Account",
    "Notifications",
    "Security",
    "About & Language",
};

static const struct {
    const char *label;
    const char *placeholder;
} SETTINGS_PROFILE_FIELDS[] = {
    {"Display name", "shown instead of your @name (optional)"},
    {"Status", "what you are up to (optional)"},
    {"Bio", "a few words about you (optional)"},
};

static void settings_small(StrSlice text, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_WORDS,
    }));
}

static void settings_heading(const char *text) {
    CLAY_TEXT(clay_str(str_from_cstr(text)), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_BOLD,
        .fontSize = FONT_SIZE_BODY,
        .textColor = THEME_TEXT,
    }));
}

static void settings_button(const char *id, StrSlice label, bool is_primary) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    bool hovered = Clay_PointerOver(eid);
    Clay_Color idle = is_primary ? THEME_BUTTON : THEME_BUTTON_QUIET;
    Clay_Color hover = is_primary ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    CLAY({
        .id = eid,
        .layout = {.padding = {THEME_PAD_M, THEME_PAD_M, 7, 7}},
        .backgroundColor = hovered ? hover : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_primary ? THEME_TEXT_ON_ACCENT : THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void settings_action_id(Clay_ElementId eid, UiIconKind icon, StrSlice label, Arena *frame) {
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

static void settings_action(const char *id, UiIconKind icon, StrSlice label, Arena *frame) {
    settings_action_id(Clay_GetElementId(clay_str(str_from_cstr(id))), icon, label, frame);
}

static void settings_text_action(const char *id, StrSlice label) {
    Clay_ElementId eid = Clay_GetElementId(clay_str(str_from_cstr(id)));
    bool hovered = Clay_PointerOver(eid);
    CLAY({
        .id = eid,
        .layout = {.padding = {8, 8, 5, 5}},
        .backgroundColor = hovered ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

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
            CLAY_TEXT(clay_str(str_from_cstr(theme->is_light ? "Light" : "Dark")), CLAY_TEXT_CONFIG({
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

static void settings_tab_appearance(const AppState *state, Arena *frame) {
    const UiTheme *active = ui_theme_active();
    settings_heading("VS Code Color Themes");
    settings_small(str_from_cstr("Pick a built-in VS Code preset or import any VS Code "
                                 "*-color-theme.json file."),
                   THEME_TEXT_DIM);

    size_t count = ui_theme_preset_count();
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 6}}) {
        for (size_t i = 0; i < count; i += 2) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
                const UiTheme *left = ui_theme_preset_at(i);
                bool left_active = !active->is_custom && strcmp(active->id, left->id) == 0;
                settings_theme_card(SETTINGS_THEME_PRESET_ID, (uint32_t)i, left, left_active);
                if (i + 1 < count) {
                    const UiTheme *right = ui_theme_preset_at(i + 1);
                    bool right_active = !active->is_custom && strcmp(active->id, right->id) == 0;
                    settings_theme_card(SETTINGS_THEME_PRESET_ID, (uint32_t)(i + 1), right,
                                        right_active);
                } else {
                    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
                }
            }
        }
    }

    if (state->custom_theme_count > 0) {
        settings_small(str_from_cstr("Imported VS Code themes"), THEME_TEXT_DIM);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 6}}) {
            for (size_t i = 0; i < state->custom_theme_count; i += 2) {
                CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6}}) {
                    const UiTheme *left = &state->custom_themes[i];
                    bool left_active = active->is_custom && strcmp(active->id, left->id) == 0;
                    settings_theme_card(SETTINGS_THEME_CUSTOM_ID, (uint32_t)i, left, left_active);
                    if (i + 1 < state->custom_theme_count) {
                        const UiTheme *right = &state->custom_themes[i + 1];
                        bool right_active = active->is_custom && strcmp(active->id, right->id) == 0;
                        settings_theme_card(SETTINGS_THEME_CUSTOM_ID, (uint32_t)(i + 1), right,
                                            right_active);
                    } else {
                        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
                    }
                }
            }
        }
    }

    settings_syntax_preview();

    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .childGap = 8,
                     .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        settings_action(SETTINGS_THEME_IMPORT_ID, UI_ICON_PLUS,
                        str_from_cstr("Import VS Code Theme (.json)..."), frame);
    }
    if (state->theme_import_error[0] != '\0') {
        settings_small(str_from_cstr(state->theme_import_error), THEME_STATUS_ERROR);
    }
}

static void settings_choice_button(const char *id_prefix, uint32_t index, const char *label,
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

static void settings_read_receipts_toggle(const AppState *state) {
    bool is_on = state->prefs.read_receipts;
    Clay_ElementId eid = CLAY_ID(SETTINGS_READ_RECEIPTS_ID);
    bool hovered = Clay_PointerOver(eid);
    CLAY({
        .id = eid,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {12, 12, 10, 10},
                   .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .childGap = 3},
        .backgroundColor = hovered ? THEME_ROW_HOVER : THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 12,
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                CLAY_TEXT(CLAY_STRING("Send & show read receipts (Seen by)"), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_SMALL_BOLD,
                    .fontSize = FONT_SIZE_SMALL,
                    .textColor = THEME_TEXT,
                }));
            }
            account_switch_pill(is_on);
        }
        settings_small(str_from_cstr("When on, channel members can see how far you have read, and you see "
                                     "\"Seen by\" under your messages. Off: your read position stays private."),
                       THEME_TEXT_DIM);
    }
}

static void settings_tab_display(const AppState *state, Arena *frame) {
    settings_heading("Display & Accessibility");
    settings_small(str_from_cstr("Adjust text scale, message density, and motion preferences. "
                                 "Changes apply immediately and are saved automatically."),
                   THEME_TEXT_DIM);

    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = CLAY_PADDING_ALL(10),
                     .childGap = 8},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(6),
          .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)}}) {
        CLAY_TEXT(CLAY_STRING("Text Zoom (Cmd/Ctrl +, -, 0)"), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
        }));
        CLAY({.layout = {.childGap = 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            settings_text_action(SETTINGS_ZOOM_OUT_ID, str_from_cstr(" - "));
            CLAY_TEXT(clay_str(ui_frame_format(frame, "%u%%", (unsigned)state->prefs.zoom_pct)),
                      CLAY_TEXT_CONFIG({
                          .fontId = FONT_ID_BOLD,
                          .fontSize = FONT_SIZE_BODY,
                          .textColor = THEME_TEXT,
                          .wrapMode = CLAY_TEXT_WRAP_NONE,
                      }));
            settings_text_action(SETTINGS_ZOOM_IN_ID, str_from_cstr(" + "));
            settings_text_action(SETTINGS_ZOOM_RESET_ID, str_from_cstr("Reset 100%"));
        }
    }

    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = CLAY_PADDING_ALL(10),
                     .childGap = 8},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(6),
          .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)}}) {
        CLAY_TEXT(CLAY_STRING("Message Density"), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
        }));
        CLAY({.layout = {.childGap = 8}}) {
            settings_choice_button(SETTINGS_DENSITY_ID, (uint32_t)UI_DENSITY_COMFORTABLE,
                                   "Comfortable", state->prefs.density == UI_DENSITY_COMFORTABLE);
            settings_choice_button(SETTINGS_DENSITY_ID, (uint32_t)UI_DENSITY_COMPACT,
                                   "Compact", state->prefs.density == UI_DENSITY_COMPACT);
        }
    }

    bool rm = state->prefs.reduced_motion;
    Clay_ElementId rm_id = CLAY_ID(SETTINGS_REDUCED_MOTION_ID);
    CLAY({
        .id = rm_id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {12, 12, 10, 10},
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = Clay_PointerOver(rm_id) ? THEME_ROW_HOVER : (rm ? THEME_ROW_ACTIVE : THEME_INPUT_BG),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = rm ? THEME_FOCUS_BORDER : THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        const char *label = rm ? "[ON] Reduced Motion (animated emotes paused on frame 0)"
                               : "[OFF] Reduced Motion (click to pause animated emotes)";
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = rm ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
        }));
    }

    bool unfurl = state->prefs.link_unfurling;
    Clay_ElementId unfurl_id = CLAY_ID(SETTINGS_LINK_UNFURL_ID);
    CLAY({
        .id = unfurl_id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {12, 12, 10, 10},
                   .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .childGap = 3},
        .backgroundColor = Clay_PointerOver(unfurl_id) ? THEME_ROW_HOVER : (unfurl ? THEME_ROW_ACTIVE : THEME_INPUT_BG),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = unfurl ? THEME_FOCUS_BORDER : THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        const char *label = unfurl ? "[ON] Link Previews (Client-Side OpenGraph Unfurling)"
                                   : "[OFF] Link Previews (Opt-in; off by default for IP privacy)";
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = unfurl ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
        }));
        settings_small(str_from_cstr("Fetches link titles directly from your device (never via the hub) "
                                     "with no cookies and strict private-IP blocking."),
                       unfurl ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM);
    }
    settings_read_receipts_toggle(state);

    bool tr_on = state->prefs.translate_enabled;
    CLAY({
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {12, 12, 10, 10},
                   .layoutDirection = CLAY_TOP_TO_BOTTOM,
                   .childGap = 6},
        .backgroundColor = THEME_INPUT_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = tr_on ? THEME_FOCUS_BORDER : THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        Clay_ElementId tr_id = CLAY_ID(SETTINGS_TRANSLATE_TOGGLE_ID);
        CLAY({
            .id = tr_id,
            .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
            .backgroundColor = Clay_PointerOver(tr_id) ? THEME_ROW_HOVER : THEME_INPUT_BG,
            .cornerRadius = CLAY_CORNER_RADIUS(4),
        }) {
            const char *tr_lbl = tr_on
                                     ? "[ON] Message Translation (Opt-in LibreTranslate)"
                                     : "[OFF] Message Translation (Disabled by default for E2EE privacy)";
            CLAY_TEXT(clay_str(str_from_cstr(tr_lbl)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = tr_on ? THEME_BUTTON : THEME_TEXT,
            }));
        }
        settings_small(ui_frame_format(frame, "Endpoint: %s  |  Target: %s",
                                       state->prefs.translate_url, state->prefs.translate_lang),
                       THEME_TEXT_DIM);
        CLAY({.layout = {.childGap = 8}}) {
            settings_action(SETTINGS_TRANSLATE_CONFIG_ID, UI_ICON_SLIDERS,
                            str_from_cstr("Configure endpoint & language..."), frame);
        }
    }
}

static void settings_avatar_preview(const AppState *state, Arena *frame) {
    const float size = 84.0f;
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    if (state->avatar_edit.stage == AVATAR_EDIT_NEW && state->avatar_edit.preview != NULL) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size)}},
              .image = {.imageData = state->avatar_edit.preview}}) {}
        return;
    }
    if (state->avatar_edit.stage == AVATAR_EDIT_REMOVE && self != NULL) {
        DirUser without = *self;
        without.avatar.has_avatar = false;
        avatar_view(state, &without, size, true, frame);
        return;
    }
    avatar_view(state, self, size, true, frame);
}

static void settings_tab_profile(const AppState *state, Arena *frame) {
    settings_heading("Profile");
    settings_small(ui_frame_format(frame, "Everyone on this server sees these next to @%s.",
                                   state->config.user_name),
                   THEME_TEXT_DIM);

    CLAY({.layout = {.childGap = THEME_PAD_M, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        settings_avatar_preview(state, frame);
        CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = THEME_PAD_S}}) {
            settings_action(MODAL_AVATAR_PICK_ID, UI_ICON_PLUS, str_from_cstr("Upload photo..."), frame);
            settings_action(MODAL_AVATAR_REMOVE_ID, UI_ICON_CLOSE, str_from_cstr("Remove photo"), frame);
            settings_small(str_from_cstr("Cropped to a square from the center."), THEME_TEXT_DIM);
        }
    }

    for (uint32_t i = 0; i < 3u; i++) {
        InputFieldIndex index = (InputFieldIndex)(INPUT_FIELD_MODAL + i);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 6}}) {
            settings_small(str_from_cstr(SETTINGS_PROFILE_FIELDS[i].label), THEME_TEXT_DIM);
            input_bar_field(state, &state->modal_inputs[i],
                            str_from_cstr(SETTINGS_PROFILE_FIELDS[i].placeholder),
                            i == state->modal_focus, index, false, frame);
        }
    }
    account_settings_profile_extras(state, frame);

    const char *status = NULL;
    if (state->avatar_edit.stage == AVATAR_EDIT_CHOOSING) {
        status = "Choose a photo...";
    } else if (state->avatar_edit.stage == AVATAR_EDIT_PREPARING) {
        status = "Cropping the photo...";
    }
    if (status != NULL) {
        settings_small(str_from_cstr(status), THEME_TEXT_DIM);
    } else if (state->modal_error[0] != '\0') {
        settings_small(str_from_cstr(state->modal_error), THEME_STATUS_ERROR);
    }
}

static void settings_device_list(const char *heading, const char *id_prefix,
                                 const CallDeviceInfo *items, uint32_t count,
                                 uint32_t selected_id) {
    settings_small(str_from_cstr(heading), THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 4}}) {
        uint32_t shown = (count > 4u) ? 4u : count;
        if (shown == 0) {
            settings_small(str_from_cstr("No devices detected."), THEME_OFFLINE);
        }
        for (uint32_t i = 0; i < shown; i++) {
            bool is_sel = items[i].id == selected_id;
            Clay_ElementId eid = Clay_GetElementIdWithIndex(clay_str(str_from_cstr(id_prefix)), i);
            Clay_Color bg = is_sel ? THEME_ROW_ACTIVE : THEME_INPUT_BG;
            CLAY({
                .id = eid,
                .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                           .padding = {THEME_PAD_M, THEME_PAD_M, 6, 6}},
                .backgroundColor = (Clay_PointerOver(eid) && !is_sel) ? THEME_ROW_HOVER : bg,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}},
                      .clip = {.horizontal = true}}) {
                    CLAY_TEXT(clay_str(str_from_cstr(items[i].name)), CLAY_TEXT_CONFIG({
                        .fontId = is_sel ? FONT_ID_SMALL_BOLD : FONT_ID_SMALL,
                        .fontSize = FONT_SIZE_SMALL,
                        .textColor = is_sel ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                        .wrapMode = CLAY_TEXT_WRAP_NONE,
                    }));
                }
            }
        }
    }
}

static void settings_tab_devices(const AppState *state, Arena *frame) {
    settings_heading("Audio & Video Devices");
    settings_small(str_from_cstr("Select default call hardware and IP privacy mode."), THEME_TEXT_DIM);
    uint32_t sel_mic = 0, sel_spk = 0, sel_cam = 0;
    if (state->call.engine != NULL) {
        call_engine_selected_devices(state->call.engine, &sel_mic, &sel_spk, &sel_cam);
    }
    settings_device_list("Microphone", MODAL_CALL_MIC_ID, state->call.devices.mics,
                         state->call.devices.mic_count, sel_mic);
    settings_device_list("Speaker", MODAL_CALL_SPEAKER_ID, state->call.devices.speakers,
                         state->call.devices.speaker_count, sel_spk);
    settings_device_list("Camera", MODAL_CALL_CAMERA_ID, state->call.devices.cameras,
                         state->call.devices.camera_count, sel_cam);

    bool relay = state->call.relay_only_pref;
    Clay_ElementId relay_id = CLAY_ID(MODAL_CALL_RELAY_ID);
    CLAY({
        .id = relay_id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {THEME_PAD_M, THEME_PAD_M, 8, 8}},
        .backgroundColor = Clay_PointerOver(relay_id) ? THEME_ROW_HOVER : (relay ? THEME_ROW_ACTIVE : THEME_INPUT_BG),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        const char *label = relay ? "[ON] Relay-Only Privacy Mode (IP hidden from peers)"
                                  : "[OFF] Relay-Only Privacy Mode (click to hide your IP)";
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = relay ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
        }));
    }

    bool blur = state->prefs.call_background_blur;
    Clay_ElementId blur_id = CLAY_ID(SETTINGS_CALL_BLUR_ID);
    CLAY({
        .id = blur_id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {THEME_PAD_M, THEME_PAD_M, 8, 8}},
        .backgroundColor = Clay_PointerOver(blur_id) ? THEME_ROW_HOVER : (blur ? THEME_ROW_ACTIVE : THEME_INPUT_BG),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        const char *blbl = blur ? "[ON] Background Blur (local CPU portrait filter)"
                                : "[OFF] Background Blur (click to enable on outgoing camera)";
        CLAY_TEXT(clay_str(str_from_cstr(blbl)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = blur ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
        }));
    }

    bool cc = state->prefs.call_live_captions;
    Clay_ElementId cc_id = CLAY_ID(SETTINGS_CALL_CAPTIONS_ID);
    CLAY({
        .id = cc_id,
        .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                   .padding = {THEME_PAD_M, THEME_PAD_M, 8, 8}},
        .backgroundColor = Clay_PointerOver(cc_id) ? THEME_ROW_HOVER : (cc ? THEME_ROW_ACTIVE : THEME_INPUT_BG),
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        const char *clbl = cc ? "[ON] On-Device Live Captions (zero cloud audio)"
                              : "[OFF] On-Device Live Captions (opt-in local transcription)";
        CLAY_TEXT(clay_str(str_from_cstr(clbl)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = cc ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
        }));
    }

    if (state->huddle.calendar_loaded && state->huddle.calendar.count > 0) {
        settings_small(ui_frame_format(frame, "Calendar (.ics): %u meeting(s) loaded",
                                       (unsigned)state->huddle.calendar.count),
                       THEME_TEXT_DIM);
    }
}

static void settings_tab_account(const AppState *state, Arena *frame) {
    settings_heading("Account & Security");
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .padding = CLAY_PADDING_ALL(12),
                     .childGap = 6},
          .backgroundColor = THEME_INPUT_BG,
          .cornerRadius = CLAY_CORNER_RADIUS(6),
          .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)}}) {
        settings_small(ui_frame_format(frame, "Account: @%s", state->config.user_name), THEME_TEXT);
        char server[ACCOUNT_ENDPOINT_MAX_BYTES];
        app_server_label(&state->config, server, sizeof(server));
        settings_small(ui_frame_format(frame, "Server: %s%s", server, state->config.use_tls ? " (TLS)" : ""),
                       THEME_TEXT_DIM);
        if (state->e2ee.has_identity) {
            settings_small(ui_frame_format(frame, "E2EE Identity: %.*s",
                                           (int)E2EE_FINGERPRINT_CHARS,
                                           state->e2ee.self_fingerprint),
                           THEME_TEXT_DIM);
        }
        if (state->account.has_hub_identity) {
            settings_small(ui_frame_format(frame, "Pinned Hub Key: %.*s",
                                           (int)AUTH_FINGERPRINT_CHARS,
                                           state->account.hub_fingerprint),
                           THEME_TEXT_DIM);
        }
    }
    if (app_workspace_can_invite(state)) {
        CLAY({.layout = {.padding = {0, 0, 6, 0}}}) {
            settings_action(SETTINGS_INVITE_LINK_ID, UI_ICON_FORWARD,
                            str_from_cstr("Copy a new invite link"), frame);
        }
    }
    CLAY({.layout = {.padding = {0, 0, 6, 0}}}) {
        settings_action(MODAL_SIGN_OUT_ID, UI_ICON_CLOSE, str_from_cstr("Sign out"), frame);
    }
}

static void settings_polish_action(PolishAction action, uint32_t param, UiIconKind icon,
                                   const char *label, Arena *frame) {
    Clay_ElementId eid = Clay_GetElementIdWithIndex(CLAY_STRING(POLISH_ACTION_ID),
                                                    polish_action_index(action, param));
    settings_action_id(eid, icon, str_from_cstr(label), frame);
}

static void settings_language_section(const AppState *state) {
    const AppPolish *p = state->polish;
    settings_heading(TR("Language"));
    settings_small(str_from_cstr(TR("Untranslated text stays in English. Right-to-left languages mirror the "
                                    "layout.")),
                   THEME_TEXT_DIM);
    const char *current = state->prefs.language;
    CLAY({.layout = {.childGap = 8, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
        CLAY({.layout = {.childGap = 8}}) {
            settings_choice_button(POLISH_ACTION_ID, polish_action_index(POLISH_ACT_LANGUAGE_SET, 0),
                                   TR("System default"), current[0] == '\0');
            settings_choice_button(POLISH_ACTION_ID, polish_action_index(POLISH_ACT_LANGUAGE_SET, 1), "English",
                                   strcmp(current, "en") == 0);
        }
        uint32_t count = (p != NULL) ? p->locale_count : 0u;
        for (uint32_t row = 0; row < count; row += 4u) {
            CLAY({.layout = {.childGap = 8}}) {
                for (uint32_t i = row; i < count && i < row + 4u; i++) {
                    settings_choice_button(POLISH_ACTION_ID, polish_action_index(POLISH_ACT_LANGUAGE_SET, i + 2u),
                                           p->locales[i].name, strcmp(current, p->locales[i].tag) == 0);
                }
            }
        }
    }
}

static StrSlice settings_update_status(const AppPolish *p, Arena *frame) {
    switch (p->update_stage) {
    case POLISH_UPDATE_IDLE:        return str_from_cstr(TR("Not checked yet."));
    case POLISH_UPDATE_NO_KEY:
        return str_from_cstr(TR("This build has no pinned release key, so it cannot verify updates. "
                                "Install official releases from the project page."));
    case POLISH_UPDATE_CHECKING:    return str_from_cstr(TR("Checking..."));
    case POLISH_UPDATE_CURRENT:     return str_from_cstr(TR("Clack is up to date."));
    case POLISH_UPDATE_AVAILABLE:   return ui_frame_format(frame, TR("Version %s is available."), p->update_version);
    case POLISH_UPDATE_EXTERNAL:
        return ui_frame_format(frame, TR("Version %s is available from your package manager."), p->update_version);
    case POLISH_UPDATE_DOWNLOADING: return str_from_cstr(TR("Downloading and verifying..."));
    case POLISH_UPDATE_READY:
        return ui_frame_format(frame, TR("Version %s is downloaded and verified."), p->update_version);
    case POLISH_UPDATE_REFUSED:
        return str_from_cstr(TR("The update was refused: its signature, version or checksum did not verify."));
    case POLISH_UPDATE_FAILED:
        return ui_frame_format(frame, TR("Could not check for updates (%s)."), err_str(p->update_err));
    }
    return str_from_cstr("");
}

static void settings_updates_section(const AppState *state, Arena *frame) {
    const AppPolish *p = state->polish;
    if (p == NULL) {
        return;
    }
    settings_heading(TR("Updates"));
    bool is_on = state->prefs.update_checks;
    settings_choice_button(POLISH_ACTION_ID, polish_action_index(POLISH_ACT_UPDATE_TOGGLE, 0),
                           is_on ? TR("[ON] Check for updates once a day") : TR("[OFF] Check for updates once a day"),
                           is_on);
    settings_small(str_from_cstr(TR("Checks contact the release page (or your organization's mirror), which sees "
                                    "your IP address. Every update is Ed25519-signed and checked before it is "
                                    "saved.")),
                   THEME_TEXT_DIM);
    settings_small(settings_update_status(p, frame), THEME_TEXT);
    if (p->update_notes[0] != '\0' &&
        (p->update_stage == POLISH_UPDATE_AVAILABLE || p->update_stage == POLISH_UPDATE_READY)) {
        settings_small(str_from_cstr(p->update_notes), THEME_TEXT_DIM);
    }
    CLAY({.layout = {.childGap = 8}}) {
        if (p->update_stage != POLISH_UPDATE_NO_KEY && p->update_stage != POLISH_UPDATE_CHECKING &&
            p->update_stage != POLISH_UPDATE_DOWNLOADING) {
            settings_polish_action(POLISH_ACT_UPDATE_CHECK, 0, UI_ICON_SEARCH, TR("Check now"), frame);
        }
        if (p->update_stage == POLISH_UPDATE_AVAILABLE) {
            settings_polish_action(POLISH_ACT_UPDATE_DOWNLOAD, 0, UI_ICON_FORWARD, TR("Download"), frame);
        }
        if (p->update_stage == POLISH_UPDATE_READY) {
            settings_polish_action(POLISH_ACT_UPDATE_OPEN, 0, UI_ICON_EXPAND, TR("Open installer"), frame);
        }
    }
    if (p->update_cfg.is_mirror) {
        settings_small(ui_frame_format(frame, TR("Mirror: %s"), p->update_cfg.manifest_url), THEME_TEXT_DIM);
    }
}

static void settings_tab_about(const AppState *state, Arena *frame) {
    settings_heading("Clack");
    settings_small(ui_frame_format(frame, TR("Version %s (%s)"), CLACK_VERSION_STRING, updater_platform()),
                   THEME_TEXT_DIM);
    settings_language_section(state);
    settings_updates_section(state, frame);
}

void settings_modal_panel(const AppState *state, Arena *frame) {
    bool is_profile_busy = state->avatar_edit.stage == AVATAR_EDIT_CHOOSING ||
                           state->avatar_edit.stage == AVATAR_EDIT_PREPARING;
    CLAY({
        .id = CLAY_ID(MODAL_PANEL_ID),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(SETTINGS_MODAL_WIDTH),
                       CLAY_SIZING_FIXED(SETTINGS_MODAL_HEIGHT)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(THEME_RADIUS),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(46)},
                .padding = {THEME_PAD_L, THEME_PAD_M, 0, 0},
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
        }) {
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                CLAY_TEXT(clay_str(str_from_cstr(TR("Preferences"))), CLAY_TEXT_CONFIG({
                    .fontId = FONT_ID_BOLD,
                    .fontSize = FONT_SIZE_BODY,
                    .textColor = THEME_TEXT,
                }));
            }
            IconTool close_tool = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr(TR("Close"))};
            icon_tool(CLAY_ID(MODAL_CLOSE_ID), &close_tool, frame);
        }

        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {
            CLAY({
                .layout = {
                    .sizing = {CLAY_SIZING_FIXED(SETTINGS_NAV_WIDTH), CLAY_SIZING_GROW(0)},
                    .layoutDirection = CLAY_TOP_TO_BOTTOM,
                    .padding = CLAY_PADDING_ALL(THEME_PAD_S),
                    .childGap = 3,
                },
                .backgroundColor = THEME_SIDEBAR,
                .border = {.color = THEME_DIVIDER, .width = {.right = 1}},
            }) {
                for (uint32_t i = 0; i < (uint32_t)SETTINGS_TAB_COUNT; i++) {
                    bool active = (uint32_t)state->settings_tab == i;
                    Clay_ElementId tab_id = Clay_GetElementIdWithIndex(CLAY_STRING(SETTINGS_TAB_ID), i);
                    Clay_Color bg = active ? THEME_ROW_ACTIVE
                                           : (Clay_PointerOver(tab_id) ? THEME_ROW_HOVER : THEME_SIDEBAR);
                    CLAY({
                        .id = tab_id,
                        .layout = {
                            .sizing = {.width = CLAY_SIZING_GROW(0)},
                            .padding = {10, 10, 8, 8},
                        },
                        .backgroundColor = bg,
                        .cornerRadius = CLAY_CORNER_RADIUS(6),
                    }) {
                        CLAY_TEXT(clay_str(str_from_cstr(TR(SETTINGS_TAB_LABELS[i]))), CLAY_TEXT_CONFIG({
                            .fontId = active ? FONT_ID_SMALL_BOLD : FONT_ID_SMALL,
                            .fontSize = FONT_SIZE_SMALL,
                            .textColor = active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                            .wrapMode = CLAY_TEXT_WRAP_NONE,
                        }));
                    }
                }
            }

            CLAY({
                .id = CLAY_ID("SettingsBodyScroll"),
                .layout = {
                    .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                    .layoutDirection = CLAY_TOP_TO_BOTTOM,
                    .padding = CLAY_PADDING_ALL(THEME_PAD_L),
                    .childGap = THEME_PAD_M,
                },
                .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
            }) {
                switch (state->settings_tab) {
                case SETTINGS_TAB_APPEARANCE: settings_tab_appearance(state, frame); break;
                case SETTINGS_TAB_DISPLAY:    settings_tab_display(state, frame); break;
                case SETTINGS_TAB_PROFILE:    settings_tab_profile(state, frame); break;
                case SETTINGS_TAB_DEVICES:    settings_tab_devices(state, frame); break;
                case SETTINGS_TAB_ACCOUNT:    settings_tab_account(state, frame); break;
                case SETTINGS_TAB_NOTIFICATIONS: account_settings_notifications(state, frame); break;
                case SETTINGS_TAB_SECURITY:   account_settings_security(state, frame); break;
                case SETTINGS_TAB_ABOUT:      settings_tab_about(state, frame); break;
                case SETTINGS_TAB_COUNT:      break;
                }
            }
        }

        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(50)},
                .padding = {THEME_PAD_L, THEME_PAD_L, 0, 0},
                .childGap = THEME_PAD_S,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .border = {.color = THEME_DIVIDER, .width = {.top = 1}},
        }) {
            settings_small(ui_frame_format(frame, TR("Theme: %s"), ui_theme_active()->name),
                           THEME_TEXT_DIM);
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
            if (state->settings_tab == SETTINGS_TAB_PROFILE) {
                settings_button(MODAL_CANCEL_ID, str_from_cstr(TR("Cancel")), false);
                settings_button(MODAL_SUBMIT_ID, str_from_cstr(TR("Save")), !is_profile_busy);
            } else if (state->settings_tab == SETTINGS_TAB_NOTIFICATIONS) {
                settings_button(MODAL_CANCEL_ID, str_from_cstr(TR("Done")), false);
                settings_button(MODAL_SUBMIT_ID, str_from_cstr(TR("Save")), true);
            } else {
                settings_button(MODAL_CANCEL_ID, str_from_cstr(TR("Done")), true);
            }
        }
    }
}
