#include "ui/components/settings/settings_internal.h"

#include "core/i18n.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/dialogs/modals.h"
#include "ui/render/view.h"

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

static void settings_header(Arena *frame) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(46)},
            .padding = {THEME_PAD_L, THEME_PAD_M, 0, 0},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            settings_heading(TR("Preferences"));
        }
        IconTool close_tool = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr(TR("Close"))};
        icon_tool(CLAY_ID(MODAL_CLOSE_ID), &close_tool, frame);
    }
}

static void settings_nav_row(uint32_t index, bool is_active) {
    Clay_ElementId tab_id = Clay_GetElementIdWithIndex(CLAY_STRING(SETTINGS_TAB_ID), index);
    Clay_Color idle = Clay_PointerOver(tab_id) ? THEME_ROW_HOVER : THEME_SIDEBAR;
    CLAY({
        .id = tab_id,
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {10, 10, 8, 8},
        },
        .backgroundColor = is_active ? THEME_ROW_ACTIVE : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .clip = {.horizontal = true},
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(TR(SETTINGS_TAB_LABELS[index]))), CLAY_TEXT_CONFIG({
            .fontId = is_active ? FONT_ID_SMALL_BOLD : FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void settings_nav(const AppState *state) {
    bool is_rtl = i18n_active_is_rtl();
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(SETTINGS_NAV_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = CLAY_PADDING_ALL(THEME_PAD_S),
            .childGap = 3,
        },
        .backgroundColor = THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER,
                   .width = is_rtl ? (Clay_BorderWidth){.left = 1} : (Clay_BorderWidth){.right = 1}},
    }) {
        for (uint32_t i = 0; i < (uint32_t)SETTINGS_TAB_COUNT; i++) {
            settings_nav_row(i, (uint32_t)state->settings_tab == i);
        }
    }
}

static void settings_body(const AppState *state, Arena *frame) {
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
        case SETTINGS_TAB_APPEARANCE:    settings_tab_appearance(state, frame); break;
        case SETTINGS_TAB_DISPLAY:       settings_tab_display(state, frame); break;
        case SETTINGS_TAB_PROFILE:       settings_tab_profile(state, frame); break;
        case SETTINGS_TAB_DEVICES:       settings_tab_devices(state, frame); break;
        case SETTINGS_TAB_ACCOUNT:       settings_tab_account(state, frame); break;
        case SETTINGS_TAB_NOTIFICATIONS: account_settings_notifications(state, frame); break;
        case SETTINGS_TAB_SECURITY:      account_settings_security(state, frame); break;
        case SETTINGS_TAB_ABOUT:         settings_tab_about(state, frame); break;
        case SETTINGS_TAB_COUNT:         break;
        }
    }
}

static void settings_footer(const AppState *state, Arena *frame) {
    bool is_profile_busy = state->avatar_edit.stage == AVATAR_EDIT_CHOOSING ||
                           state->avatar_edit.stage == AVATAR_EDIT_PREPARING;
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(50)},
            .padding = {THEME_PAD_L, THEME_PAD_L, 0, 0},
            .childGap = THEME_PAD_S,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .border = {.color = THEME_DIVIDER, .width = {.top = 1}},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
            settings_small(ui_frame_format(frame, TR("Theme: %s"), ui_theme_active()->name), THEME_TEXT_DIM);
        }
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

void settings_modal_panel(const AppState *state, Arena *frame) {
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
        settings_header(frame);
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {
            if (i18n_active_is_rtl()) {
                settings_body(state, frame);
                settings_nav(state);
            } else {
                settings_nav(state);
                settings_body(state, frame);
            }
        }
        settings_footer(state, frame);
    }
}
