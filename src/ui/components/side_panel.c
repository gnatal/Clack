#include "ui/components/side_panel.h"

#include "ui/components/account_views.h"
#include "ui/components/avatar.h"
#include "ui/components/icon.h"
#include "ui/view.h"
#include "ui/theme.h"

static void side_panel_dot(Clay_Color color, float size) {
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size)}},
        .backgroundColor = color,
        .cornerRadius = CLAY_CORNER_RADIUS(size / 2.0f),
    }) {}
}

static void side_panel_small_text(StrSlice text, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    }));
}

void side_panel_header(StrSlice title, Clay_Color dot, StrSlice subtitle) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_HEADER_HEIGHT)},
            .padding = {THEME_PAD_L, THEME_PAD_M, 0, 0},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            .childGap = 2,
        },
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        CLAY_TEXT(clay_str(title), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
        CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            side_panel_dot(dot, 8.0f);
            side_panel_small_text(subtitle, THEME_TEXT_DIM);
        }
    }
}

static void side_panel_plus_button(const char *button_id) {
    CLAY({
        .id = Clay_GetElementId(clay_str(str_from_cstr(button_id))),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(22), CLAY_SIZING_FIXED(22)},
            .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_Hovered() ? THEME_BUTTON_QUIET : THEME_SIDEBAR,
        .cornerRadius = CLAY_CORNER_RADIUS(4),
    }) {
        CLAY_TEXT(CLAY_STRING("+"), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
        }));
    }
}

// Fixed height whether or not there is a "+" button, so sections line up.
void side_panel_section_title(StrSlice title, const char *button_id) {
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {THEME_PAD_M, THEME_PAD_S, THEME_PAD_M, THEME_PAD_S},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        side_panel_small_text(title, THEME_TEXT_DIM);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        // No early return inside a CLAY() block: leaving it skips closing the
        // element and corrupts the whole layout tree for the frame.
        if (button_id == NULL) {
            CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(22), CLAY_SIZING_FIXED(22)}}}) {}
        } else {
            side_panel_plus_button(button_id);
        }
    }
}

float side_panel_row_height(const AppState *state) {
    return (state->prefs.density == UI_DENSITY_COMPACT) ? 25.0f : 30.0f;
}

float side_panel_avatar_size(const AppState *state) {
    return (state->prefs.density == UI_DENSITY_COMPACT) ? 18.0f : 22.0f;
}

// The ring is a circle in the row's own colour (Clay borders are drawn
// square here), so it cuts the dot cleanly out of the avatar on any row.
void side_panel_avatar(const AppState *state, const DirUser *user, Clay_Color ring, Arena *frame) {
    float size = side_panel_avatar_size(state);
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size)}}}) {
        avatar_view(state, user, size, false, frame);
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(11), CLAY_SIZING_FIXED(11)},
                         .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
              .backgroundColor = ring,
              .cornerRadius = CLAY_CORNER_RADIUS(5.5f),
              .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {2, 2},
                           .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM,
                                            .parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM},
                           .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH}}) {
            side_panel_dot(account_presence_color(user->presence), 7.0f);
        }
    }
}

static void side_panel_badge(uint32_t count, Arena *frame) {
    StrSlice text = (count > 99u) ? str_from_cstr("99+") : ui_frame_format(frame, "%u", count);
    CLAY({
        .layout = {.padding = {7, 7, 1, 1}},
        .backgroundColor = THEME_BADGE,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
    }) {
        side_panel_small_text(text, THEME_TEXT_ON_ACCENT);
    }
}

void side_panel_nav_row(Clay_ElementId id, UiIconKind icon, const char *label, bool is_active, bool is_bold,
                        uint32_t badge, Arena *frame) {
    Clay_Color background = THEME_SIDEBAR;
    if (is_active) {
        background = THEME_ROW_ACTIVE;
    } else if (Clay_PointerOver(id)) {
        background = THEME_ROW_HOVER;
    }
    Clay_Color fg = is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT;
    CLAY({
        .id = id,
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
            .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
            .childGap = 10,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = background,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(icon, 16.0f, is_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT_DIM, frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
            CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
                .fontId = (is_active || is_bold) ? FONT_ID_BOLD : FONT_ID_BODY,
                .fontSize = FONT_SIZE_BODY,
                .textColor = fg,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
        }
        if (badge > 0u) {
            side_panel_badge(badge, frame);
        }
    }
}
