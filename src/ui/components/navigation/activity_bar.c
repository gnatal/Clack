#include "ui/components/navigation/activity_bar.h"

#include <stdio.h>

#include "core/i18n.h"
#include "ui/render/clay_util.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/dialogs/admin_console.h"
#include "ui/components/widgets/avatar.h"
#include "ui/components/widgets/icon.h"
#include "ui/components/dialogs/modals.h"
#include "ui/components/navigation/sidebar.h"
#include "ui/render/rich_view.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define TILE_SIZE      40.0f
#define INDICATOR_W    3.0f
#define DOT_SIZE       10.0f
#define BADGE_MIN_W    18.0f
#define USER_MENU_W    240.0f

static Clay_Color activity_dot_color(ConnStatusDot dot) {
    switch (dot) {
    case STATUS_DOT_ONLINE:     return THEME_STATUS_OK;
    case STATUS_DOT_CONNECTING: return THEME_STATUS_WAIT;
    case STATUS_DOT_OFFLINE:    return THEME_OFFLINE;
    case STATUS_DOT_ERROR:      return THEME_STATUS_ERROR;
    }
    return THEME_OFFLINE;
}

static void activity_label(StrSlice text, uint16_t font, uint16_t size, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.fontId = font, .fontSize = size, .textColor = color}));
}

static void activity_tile_overlays(const ActivityTile *tile, Arena *frame) {
    if (tile->unread > 0) {
        StrSlice count = (tile->unread > 99u) ? str_from_cstr("99+") : ui_frame_format(frame, "%u", tile->unread);
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_FIT(BADGE_MIN_W, 64), CLAY_SIZING_FIXED(16)},
                .padding = {4, 4, 0, 0},
                .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = THEME_BADGE,
            .cornerRadius = CLAY_CORNER_RADIUS(8),
            .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                         .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_TOP},
                         .offset = {6, -4},
                         .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH},
        }) {
            activity_label(count, FONT_ID_SMALL_BOLD, FONT_SIZE_SMALL - 2, THEME_TEXT_ON_ACCENT);
        }
    }
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_FIXED(DOT_SIZE), CLAY_SIZING_FIXED(DOT_SIZE)}},
        .backgroundColor = activity_dot_color(tile->status),
        .cornerRadius = CLAY_CORNER_RADIUS(DOT_SIZE / 2.0f),
        .border = {.color = THEME_ACTIVITY_BAR, .width = CLAY_BORDER_OUTSIDE(2)},
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                     .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM,
                                      .parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM},
                     .offset = {3, 3},
                     .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH},
    }) {}
}

static void activity_tile(const AppState *state, uint32_t index, Arena *frame) {
    const ActivityTile *tile = &state->rail.tiles[index];
    bool is_active = index == state->rail.active;
    bool is_rtl = i18n_active_is_rtl();
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(TILE_SIZE)},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        if (!is_rtl) {
            CLAY({
                .layout = {.sizing = {CLAY_SIZING_FIXED(INDICATOR_W),
                                      CLAY_SIZING_FIXED(is_active ? TILE_SIZE - 8.0f : 0.0f)}},
                .backgroundColor = THEME_TEXT,
                .cornerRadius = CLAY_CORNER_RADIUS(1),
            }) {}
        }
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
                         .childAlignment = {.x = CLAY_ALIGN_X_CENTER}}}) {
            bool is_hovered = Clay_PointerOver(CLAY_IDI(ACTIVITY_BAR_TILE_ID, index));
            CLAY({
                .id = CLAY_IDI(ACTIVITY_BAR_TILE_ID, index),
                .layout = {
                    .sizing = {CLAY_SIZING_FIXED(TILE_SIZE), CLAY_SIZING_FIXED(TILE_SIZE)},
                    .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = (is_active || is_hovered) ? THEME_ROW_ACTIVE : THEME_BUTTON_QUIET,
                .cornerRadius = CLAY_CORNER_RADIUS(is_active ? 12 : 20),
            }) {
                activity_label(str_from_cstr(tile->initials), FONT_ID_BOLD, FONT_SIZE_BODY,
                               is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT);
                activity_tile_overlays(tile, frame);
            }
        }
        if (is_rtl) {
            CLAY({
                .layout = {.sizing = {CLAY_SIZING_FIXED(INDICATOR_W),
                                      CLAY_SIZING_FIXED(is_active ? TILE_SIZE - 8.0f : 0.0f)}},
                .backgroundColor = THEME_TEXT,
                .cornerRadius = CLAY_CORNER_RADIUS(1),
            }) {}
        }
    }
}

static void activity_add_button(void) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(TILE_SIZE)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        bool is_hovered = Clay_PointerOver(CLAY_ID(ACTIVITY_BAR_ADD_ID));
        CLAY({
            .id = CLAY_ID(ACTIVITY_BAR_ADD_ID),
            .layout = {
                .sizing = {CLAY_SIZING_FIXED(TILE_SIZE), CLAY_SIZING_FIXED(TILE_SIZE)},
                .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = is_hovered ? THEME_ROW_HOVER : THEME_ACTIVITY_BAR,
            .cornerRadius = CLAY_CORNER_RADIUS(20),
            .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        }) {
            activity_label(str_from_cstr("+"), FONT_ID_BOLD, FONT_SIZE_HEADING, THEME_TEXT_DIM);
        }
    }
}

static StrSlice activity_self_status(const AppState *state, const DirUser *self, Arena *frame) {
    if (self == NULL) {
        return ui_frame_format(frame, "@%s", state->config.user_name);
    }
    bool has_emoji = self->has_extras && self->extras.status_emoji[0] != '\0';
    bool has_text = self->status[0] != '\0';
    if (has_emoji && has_text) {
        return ui_frame_format(frame, ":%s: %s", self->extras.status_emoji, self->status);
    }
    if (has_emoji) {
        return ui_frame_format(frame, ":%s:", self->extras.status_emoji);
    }
    if (has_text) {
        return str_from_cstr(self->status);
    }
    return ui_frame_format(frame, "@%s", state->config.user_name);
}

static void activity_menu_divider(void) {
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {0, 0, 3, 3}}}) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(1)}},
              .backgroundColor = THEME_DIVIDER}) {}
    }
}

static void activity_menu_row(Clay_ElementId eid, UiIconKind icon, const char *label, Clay_Color fg, Arena *frame) {
    bool hovered = Clay_PointerOver(eid);
    CLAY({
        .id = eid,
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {10, 10, 7, 7},
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = hovered ? THEME_ROW_HOVER : THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .clip = {.horizontal = true},
    }) {
        icon_view(icon, 14.0f, hovered ? THEME_TEXT : fg, frame);
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = hovered ? THEME_TEXT : fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void activity_user_menu_header(const AppState *state, const DirUser *self, Clay_Color dot, Arena *frame) {
    DirUser placeholder = {0};
    snprintf(placeholder.name, sizeof(placeholder.name), "%s", state->config.user_name);
    const DirUser *who = (self != NULL) ? self : &placeholder;
    const char *label = (self != NULL) ? dir_user_label(self) : state->config.user_name;
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {8, 8, 8, 8},
            .childGap = 10,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        avatar_view(state, who, 36.0f, false, frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .clip = {.horizontal = true}}) {
            rich_view_inline(state, str_from_cstr(label), FONT_ID_BOLD, THEME_TEXT, frame);
            CLAY({.layout = {.childGap = 5, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(7), CLAY_SIZING_FIXED(7)}},
                      .backgroundColor = dot, .cornerRadius = CLAY_CORNER_RADIUS(3.5f)}) {}
                rich_view_inline(state, activity_self_status(state, self, frame), FONT_ID_SMALL, THEME_TEXT_DIM, frame);
            }
        }
    }
}

static void activity_user_menu(const AppState *state, const DirUser *self, Clay_Color dot, Arena *frame) {
    bool is_rtl = i18n_active_is_rtl();
    Clay_FloatingAttachPoints attach = is_rtl
        ? (Clay_FloatingAttachPoints){.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM, .parent = CLAY_ATTACH_POINT_LEFT_BOTTOM}
        : (Clay_FloatingAttachPoints){.element = CLAY_ATTACH_POINT_LEFT_BOTTOM, .parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM};
    CLAY({
        .id = CLAY_ID("UserDockMenu"),
        .layout = {
            .sizing = {.width = CLAY_SIZING_FIXED(USER_MENU_W)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = CLAY_PADDING_ALL(6),
            .childGap = 2,
        },
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(10),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .attachPoints = attach,
                     .offset = {is_rtl ? -8.0f : 8.0f, 0.0f}, .zIndex = 12},
    }) {
        activity_user_menu_header(state, self, dot, frame);
        activity_menu_divider();
        activity_menu_row(CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(ACCT_ACT_STATUS_OPEN, 1)),
                          UI_ICON_SMILE, TR("Set status"), THEME_TEXT, frame);
        activity_menu_row(CLAY_ID(SIDEBAR_PROFILE_ID), UI_ICON_PERSON, TR("Profile"), THEME_TEXT, frame);
        activity_menu_row(CLAY_ID(SIDEBAR_SETTINGS_ID), UI_ICON_GEAR, TR("Preferences"), THEME_TEXT, frame);
        if (app_is_admin(state)) {
            activity_menu_row(CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(ADM_ACT_OPEN, 0)),
                              UI_ICON_SLIDERS, TR("Admin Console"), THEME_TEXT, frame);
        }
        activity_menu_divider();
        activity_menu_row(CLAY_ID(MODAL_SIGN_OUT_ID), UI_ICON_CLOSE, TR("Sign out"), THEME_TEXT_DIM, frame);
    }
}

static void activity_user_avatar(const AppState *state, Arena *frame) {
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    bool is_online = state->conn_status == CONN_STATUS_ONLINE;
    Clay_Color dot = is_online ? account_presence_color(app_presence_effective(state)) : THEME_OFFLINE;
    DirUser placeholder = {0};
    snprintf(placeholder.name, sizeof(placeholder.name), "%s", state->config.user_name);
    Clay_ElementId user_id = CLAY_ID(ACTIVITY_BAR_USER_ID);
    bool is_hovered = Clay_PointerOver(user_id);
    bool is_open = state->notify.is_user_menu_open && state->modal == MODAL_NONE;
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(TILE_SIZE)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({
            .id = user_id,
            .layout = {
                .sizing = {CLAY_SIZING_FIXED(TILE_SIZE), CLAY_SIZING_FIXED(TILE_SIZE)},
                .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = (is_open || is_hovered) ? THEME_ROW_HOVER : THEME_ACTIVITY_BAR,
            .cornerRadius = CLAY_CORNER_RADIUS(10),
        }) {
            avatar_view(state, (self != NULL) ? self : &placeholder, 34.0f, false, frame);
            CLAY({
                .layout = {.sizing = {CLAY_SIZING_FIXED(DOT_SIZE), CLAY_SIZING_FIXED(DOT_SIZE)}},
                .backgroundColor = dot,
                .cornerRadius = CLAY_CORNER_RADIUS(DOT_SIZE / 2.0f),
                .border = {.color = THEME_ACTIVITY_BAR, .width = CLAY_BORDER_OUTSIDE(2)},
                .floating = {.attachTo = CLAY_ATTACH_TO_PARENT,
                             .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM,
                                              .parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM},
                             .offset = {-1, -1},
                             .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH},
            }) {}
            if (is_open) {
                activity_user_menu(state, self, dot, frame);
            }
        }
    }
}

void activity_bar_layout(const AppState *state, Arena *frame) {
    bool is_rtl = i18n_active_is_rtl();
    CLAY({
        .id = CLAY_ID("ActivityBar"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(ACTIVITY_BAR_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = is_rtl ? (Clay_Padding){4, 0, THEME_PAD_M, THEME_PAD_M}
                              : (Clay_Padding){0, 4, THEME_PAD_M, THEME_PAD_M},
            .childGap = 8,
        },
        .backgroundColor = THEME_ACTIVITY_BAR,
        .border = {.color = THEME_DIVIDER,
                   .width = is_rtl ? (Clay_BorderWidth){.left = 1} : (Clay_BorderWidth){.right = 1}},
    }) {
        for (uint32_t i = 0; i < state->rail.count && i < APP_MAX_WORKSPACES; i++) {
            activity_tile(state, i, frame);
        }
        if (state->rail.can_add) {
            activity_add_button();
        }
        CLAY({.layout = {.sizing = {.height = CLAY_SIZING_GROW(0)}}}) {}
        if (state->modal != MODAL_SIGN_IN) {
            activity_user_avatar(state, frame);
        }
    }
}
