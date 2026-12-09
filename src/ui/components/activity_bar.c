#include "ui/components/activity_bar.h"

#include "ui/clay_util.h"
#include "ui/theme.h"
#include "ui/view.h"

#define TILE_SIZE      40.0f
#define INDICATOR_W    3.0f
#define DOT_SIZE       10.0f
#define BADGE_MIN_W    18.0f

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

// Badge and dot float over the tile's corners.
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
                         .offset = {6, -4}},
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
                     .offset = {3, 3}},
    }) {}
}

static void activity_tile(const AppState *state, uint32_t index, Arena *frame) {
    const ActivityTile *tile = &state->rail.tiles[index];
    bool is_active = index == state->rail.active;
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(TILE_SIZE)},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        // Active indicator: a bar on the left edge, as in VS Code.
        CLAY({
            .layout = {.sizing = {CLAY_SIZING_FIXED(INDICATOR_W),
                                  CLAY_SIZING_FIXED(is_active ? TILE_SIZE - 8.0f : 0.0f)}},
            .backgroundColor = THEME_TEXT,
            .cornerRadius = CLAY_CORNER_RADIUS(1),
        }) {}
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
            .backgroundColor = is_hovered ? THEME_BUTTON_HOVER : THEME_ACTIVITY_BAR,
            .cornerRadius = CLAY_CORNER_RADIUS(20),
            .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        }) {
            activity_label(str_from_cstr("+"), FONT_ID_BOLD, FONT_SIZE_HEADING, THEME_TEXT_DIM);
        }
    }
}

void activity_bar_layout(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("ActivityBar"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(ACTIVITY_BAR_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {0, 4, THEME_PAD_M, THEME_PAD_M},
            .childGap = 8,
        },
        .backgroundColor = THEME_ACTIVITY_BAR,
        .border = {.color = THEME_DIVIDER, .width = {.right = 1}},
    }) {
        for (uint32_t i = 0; i < state->rail.count && i < APP_MAX_WORKSPACES; i++) {
            activity_tile(state, i, frame);
        }
        if (state->rail.can_add) {
            activity_add_button();
        }
    }
}
