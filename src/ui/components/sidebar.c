#include "ui/components/sidebar.h"

#include <stdio.h>

#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/theme.h"
#include "ui/view.h"

static Clay_Color sidebar_status_color(ConnStatus status) {
    switch (status) {
    case CONN_STATUS_ONLINE:         return THEME_STATUS_OK;
    case CONN_STATUS_CONNECTING:     return THEME_STATUS_WAIT;
    case CONN_STATUS_AUTHENTICATING: return THEME_STATUS_WAIT;
    case CONN_STATUS_REFUSED:        return THEME_STATUS_ERROR;
    case CONN_STATUS_SIGNED_OUT:     return THEME_OFFLINE;
    }
    return THEME_STATUS_WAIT;
}

static void sidebar_dot(Clay_Color color, float size) {
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_FIXED(size), CLAY_SIZING_FIXED(size)}},
        .backgroundColor = color,
        .cornerRadius = CLAY_CORNER_RADIUS(size / 2.0f),
    }) {}
}

static void sidebar_small_text(StrSlice text, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
    }));
}

static void sidebar_header(const AppState *state, Arena *frame) {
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
        StrSlice server = ui_frame_format(frame, "%s:%u", state->config.server_host,
                                          (unsigned)state->config.server_port);
        CLAY_TEXT(clay_str(server), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
        }));
        CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            sidebar_dot(sidebar_status_color(state->conn_status), 8.0f);
            sidebar_small_text(str_from_cstr(app_status_label(state)), THEME_TEXT_DIM);
        }
    }
}

static void sidebar_section_title(void) {
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {THEME_PAD_L, THEME_PAD_M, THEME_PAD_M, THEME_PAD_S},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        sidebar_small_text(str_from_cstr("CHANNELS"), THEME_TEXT_DIM);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        CLAY({
            .id = CLAY_ID(SIDEBAR_NEW_CHANNEL_ID),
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
}

static void sidebar_badge(uint32_t unread, Arena *frame) {
    StrSlice text = (unread > 99) ? str_from_cstr("99+") : ui_frame_format(frame, "%u", unread);
    CLAY({
        .layout = {.padding = {7, 7, 1, 1}},
        .backgroundColor = THEME_BADGE,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
    }) {
        sidebar_small_text(text, THEME_TEXT);
    }
}

static void sidebar_channel_row(const AppState *state, uint32_t index, Arena *frame) {
    const DirChannel *channel = &state->dir.channels[index];
    bool is_active = channel->id == state->active_channel_id;
    bool has_unread = channel->unread_count > 0 && !is_active;
    Clay_Color background = THEME_SIDEBAR;
    if (is_active) {
        background = THEME_ROW_ACTIVE;
    }
    CLAY({
        .id = CLAY_IDI(SIDEBAR_ROW_ID, index),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
            .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = (!is_active && Clay_Hovered()) ? THEME_ROW_HOVER : background,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        StrSlice name = ui_frame_format(frame, "# %s", channel->name);
        CLAY_TEXT(clay_str(name), CLAY_TEXT_CONFIG({
            .fontId = (has_unread || is_active) ? FONT_ID_BOLD : FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = (has_unread || is_active) ? THEME_TEXT : THEME_TEXT_DIM,
        }));
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
        if (has_unread) {
            sidebar_badge(channel->unread_count, frame);
        }
    }
}

static void sidebar_channels(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("ChannelList"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_S, THEME_PAD_S, 0, THEME_PAD_S},
            .childGap = 1,
        },
        .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
    }) {
        // DIR_MAX_CHANNELS (256) bounds this loop and the uint32 index.
        for (uint32_t i = 0; i < (uint32_t)state->dir.channel_count; i++) {
            sidebar_channel_row(state, i, frame);
        }
    }
}

// Our avatar and name; clicking opens the profile settings.
static void sidebar_footer(const AppState *state, Arena *frame) {
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    CLAY({
        .id = CLAY_ID(SIDEBAR_PROFILE_ID),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = CLAY_PADDING_ALL(THEME_PAD_M),
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER, .width = {.top = 1}},
    }) {
        bool is_online = state->conn_status == CONN_STATUS_ONLINE;
        DirUser placeholder = {0};  // Before the first sign-in: our initial, no picture.
        snprintf(placeholder.name, sizeof(placeholder.name), "%s", state->config.user_name);
        avatar_view(state, (self != NULL) ? self : &placeholder, 30.0f, false, frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 2},
              .clip = {.horizontal = true}}) {
            const char *label = (self != NULL) ? dir_user_label(self) : state->config.user_name;
            CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
            CLAY({.layout = {.childGap = 5, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                sidebar_dot(is_online ? THEME_STATUS_OK : THEME_OFFLINE, 7.0f);
                bool has_status = self != NULL && self->status[0] != '\0';
                StrSlice line = has_status ? str_from_cstr(self->status)
                                           : ui_frame_format(frame, "@%s", state->config.user_name);
                sidebar_small_text(line, THEME_TEXT_DIM);
            }
        }
    }
}

void sidebar_layout(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("Sidebar"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(THEME_SIDEBAR_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER, .width = {.right = 1}},
    }) {
        sidebar_header(state, frame);
        sidebar_section_title();
        sidebar_channels(state, frame);
        sidebar_footer(state, frame);
    }
}
