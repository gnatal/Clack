#include "ui/components/sidebar.h"

#include <stdio.h>

#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/rich_view.h"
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
        char server_buf[ACCOUNT_ENDPOINT_MAX_BYTES];
        app_server_label(&state->config, server_buf, sizeof(server_buf));
        StrSlice server = (state->workspace.name[0] != '\0')
                              ? ui_frame_format(frame, "%s", state->workspace.name)
                              : ui_frame_format(frame, "%s", server_buf);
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

// A section heading with its "+" button (button_id: what it creates).
static void sidebar_section_title(const char *title, const char *button_id) {
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {THEME_PAD_M, THEME_PAD_S, THEME_PAD_M, THEME_PAD_S},
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        sidebar_small_text(str_from_cstr(title), THEME_TEXT_DIM);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {}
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
}

static void sidebar_badge(uint32_t unread, Arena *frame) {
    StrSlice text = (unread > 99) ? str_from_cstr("99+") : ui_frame_format(frame, "%u", unread);
    CLAY({
        .layout = {.padding = {7, 7, 1, 1}},
        .backgroundColor = THEME_BADGE,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
    }) {
        sidebar_small_text(text, THEME_TEXT_ON_ACCENT);
    }
}

// "# name", or for a DM the person's avatar with a presence dot and name.
// The ring is a circle in the row's own colour (Clay borders are drawn
// square here), so it cuts the dot cleanly out of the avatar on any row.
static void sidebar_presence_dot(bool is_online, Clay_Color ring) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(11), CLAY_SIZING_FIXED(11)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
          .backgroundColor = ring,
          .cornerRadius = CLAY_CORNER_RADIUS(5.5f),
          .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .offset = {2, 2},
                       .attachPoints = {.element = CLAY_ATTACH_POINT_RIGHT_BOTTOM,
                                        .parent = CLAY_ATTACH_POINT_RIGHT_BOTTOM},
                       .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH}}) {
        sidebar_dot(is_online ? THEME_STATUS_OK : THEME_OFFLINE, 7.0f);
    }
}

static void sidebar_row_label(const AppState *state, const DirChannel *channel, bool is_active,
                              bool is_strong, Clay_Color row_color, Arena *frame) {
    const DirUser *peer = ui_dm_peer(state, channel);
    StrSlice label = (channel->dm_peer_id == 0) ? ui_frame_format(frame, "# %s", channel->name)
                                                : ui_channel_title(state, channel, frame);
    if (peer != NULL) {
        float av = (state->prefs.density == UI_DENSITY_COMPACT) ? 18.0f : 22.0f;
        CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(av), CLAY_SIZING_FIXED(av)}}}) {
            avatar_view(state, peer, av, false, frame);
            sidebar_presence_dot(peer->is_online, row_color);
        }
    }
    Clay_Color fg = is_active ? THEME_ROW_ACTIVE_TEXT : (is_strong ? THEME_TEXT : THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
        rich_view_inline(state, label, is_strong ? FONT_ID_BOLD : FONT_ID_BODY, fg, frame);
    }
}

static void sidebar_channel_row(const AppState *state, uint32_t index, Arena *frame) {
    const DirChannel *channel = &state->dir.channels[index];
    bool in_alt_view = state->threads_view.is_active ||
                       (state->prod.b != NULL &&
                        (state->prod.b->is_later_view_open || state->prod.b->is_scheduled_view_open));
    bool is_active = !in_alt_view && channel->id == state->active_channel_id;
    bool has_unread = channel->unread_count > 0 && !is_active;
    bool has_draft = !is_active && app_channel_has_draft_or_outbox(state, channel->id);
    float row_h = (state->prefs.density == UI_DENSITY_COMPACT) ? 25.0f : 30.0f;
    Clay_Color background = THEME_SIDEBAR;
    if (is_active) {
        background = THEME_ROW_ACTIVE;
    }
    if (!is_active && Clay_PointerOver(CLAY_IDI(SIDEBAR_ROW_ID, index))) {
        background = THEME_ROW_HOVER;
    }
    CLAY({
        .id = CLAY_IDI(SIDEBAR_ROW_ID, index),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(row_h)},
            .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = background,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        sidebar_row_label(state, channel, is_active, has_unread || is_active, background, frame);
        if (has_draft && !has_unread) {
            sidebar_small_text(str_from_cstr("draft"), THEME_TEXT_DIM);
        }
        if (has_unread) {
            sidebar_badge(channel->unread_count, frame);
        }
    }
}

// Rows of one kind (channels or DMs), in Directory order. DIR_MAX_CHANNELS
// (256) bounds the loop and the uint32 index.
// With "All Unreads" on, only channels with unread messages (and the open
// one, so it does not vanish while it is being read) are listed.
static bool sidebar_row_is_listed(const AppState *state, const DirChannel *channel) {
    return !state->prod.is_unreads_filter || channel->unread_count > 0 ||
           channel->id == state->active_channel_id;
}

static void sidebar_rows(const AppState *state, bool is_dm, Arena *frame) {
    for (uint32_t i = 0; i < (uint32_t)state->dir.channel_count; i++) {
        const DirChannel *channel = &state->dir.channels[i];
        if ((channel->dm_peer_id != 0) == is_dm && sidebar_row_is_listed(state, channel)) {
            sidebar_channel_row(state, i, frame);
        }
    }
}

// Part 14A: "All Unreads" toggles the unread-only filter; its badge is the total.
static void sidebar_unreads_row(const AppState *state, Arena *frame) {
    bool is_on = state->prod.is_unreads_filter;
    Clay_Color bg = is_on ? THEME_ROW_ACTIVE
                          : (Clay_PointerOver(CLAY_ID(SIDEBAR_UNREADS_ID)) ? THEME_ROW_HOVER : THEME_SIDEBAR);
    uint32_t total = app_unread_total(state);
    CLAY({
        .id = CLAY_ID(SIDEBAR_UNREADS_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
            .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            CLAY_TEXT(CLAY_STRING("All Unreads"), CLAY_TEXT_CONFIG({
                .fontId = (is_on || total > 0) ? FONT_ID_BOLD : FONT_ID_BODY,
                .fontSize = FONT_SIZE_BODY,
                .textColor = is_on ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
            }));
        }
        if (total > 0) {
            sidebar_badge(total, frame);
        }
    }
}

static void sidebar_hint(StrSlice text) {
    CLAY({.layout = {.padding = {THEME_PAD_M, THEME_PAD_M, 2, 4}}}) {
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_OFFLINE,
            .wrapMode = CLAY_TEXT_WRAP_WORDS,
        }));
    }
}

static bool sidebar_has_dms(const AppState *state) {
    for (size_t i = 0; i < state->dir.channel_count; i++) {
        if (state->dir.channels[i].dm_peer_id != 0) {
            return true;
        }
    }
    return false;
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
        // Part 12: Threads inbox navigation row
        bool threads_active = state->threads_view.is_active;
        Clay_Color th_bg = threads_active ? THEME_ROW_ACTIVE
                                          : (Clay_PointerOver(CLAY_ID(SIDEBAR_THREADS_ID))
                                                 ? THEME_ROW_HOVER
                                                 : THEME_SIDEBAR);
        CLAY({
            .id = CLAY_ID(SIDEBAR_THREADS_ID),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
                .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = th_bg,
            .cornerRadius = CLAY_CORNER_RADIUS(6),
        }) {
            CLAY_TEXT(CLAY_STRING("Threads"), CLAY_TEXT_CONFIG({
                .fontId = threads_active ? FONT_ID_BOLD : FONT_ID_BODY,
                .fontSize = FONT_SIZE_BODY,
                .textColor = threads_active ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
            }));
        }
        sidebar_unreads_row(state, frame);
        if (state->prod.b != NULL) {
            bool later_on = state->prod.b->is_later_view_open;
            uint32_t later_cnt =
                bookmarks_count_by_status(&state->prod.b->bookmarks, BOOKMARK_IN_PROGRESS) +
                reminders_count_active(&state->prod.b->reminders);
            Clay_Color l_bg = later_on
                                  ? THEME_ROW_ACTIVE
                                  : (Clay_PointerOver(CLAY_ID(SIDEBAR_LATER_ID)) ? THEME_ROW_HOVER
                                                                                : THEME_SIDEBAR);
            CLAY({
                .id = CLAY_ID(SIDEBAR_LATER_ID),
                .layout = {
                    .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
                    .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
                    .childGap = 8,
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = l_bg,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                    CLAY_TEXT(CLAY_STRING("Later"), CLAY_TEXT_CONFIG({
                        .fontId = (later_on || later_cnt > 0) ? FONT_ID_BOLD : FONT_ID_BODY,
                        .fontSize = FONT_SIZE_BODY,
                        .textColor = later_on ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                    }));
                }
                if (later_cnt > 0) {
                    sidebar_badge(later_cnt, frame);
                }
            }

            bool sched_on = state->prod.b->is_scheduled_view_open;
            uint32_t sched_cnt = (uint32_t)state->prod.b->scheduled_count;
            Clay_Color s_bg = sched_on
                                  ? THEME_ROW_ACTIVE
                                  : (Clay_PointerOver(CLAY_ID(SIDEBAR_SCHEDULED_ID)) ? THEME_ROW_HOVER
                                                                                    : THEME_SIDEBAR);
            CLAY({
                .id = CLAY_ID(SIDEBAR_SCHEDULED_ID),
                .layout = {
                    .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)},
                    .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
                    .childGap = 8,
                    .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
                },
                .backgroundColor = s_bg,
                .cornerRadius = CLAY_CORNER_RADIUS(6),
            }) {
                CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
                    CLAY_TEXT(CLAY_STRING("Scheduled"), CLAY_TEXT_CONFIG({
                        .fontId = sched_on ? FONT_ID_BOLD : FONT_ID_BODY,
                        .fontSize = FONT_SIZE_BODY,
                        .textColor = sched_on ? THEME_ROW_ACTIVE_TEXT : THEME_TEXT,
                    }));
                }
                if (sched_cnt > 0) {
                    sidebar_badge(sched_cnt, frame);
                }
            }
        }
        if (state->prod.is_unreads_filter && app_unread_total(state) == 0) {
            sidebar_hint(str_from_cstr("You're all caught up."));
        }
        sidebar_section_title("CHANNELS", SIDEBAR_NEW_CHANNEL_ID);
        sidebar_rows(state, false, frame);
        sidebar_section_title("DIRECT MESSAGES", SIDEBAR_NEW_DM_ID);
        sidebar_rows(state, true, frame);
        if (!sidebar_has_dms(state)) {
            sidebar_hint(str_from_cstr("Click someone in the member list, or +, to message them."));
        }
    }
}

// Our avatar and name (opens Profile), plus a Themes/Settings shortcut button.
static void sidebar_footer(const AppState *state, Arena *frame) {
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    CLAY({
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .padding = {THEME_PAD_S, THEME_PAD_S, THEME_PAD_S, THEME_PAD_S},
            .childGap = 4,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .border = {.color = THEME_DIVIDER, .width = {.top = 1}},
    }) {
        CLAY({
            .id = CLAY_ID(SIDEBAR_PROFILE_ID),
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .padding = {THEME_PAD_S, THEME_PAD_S, THEME_PAD_S, THEME_PAD_S},
                .childGap = 8,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : THEME_SIDEBAR,
            .cornerRadius = CLAY_CORNER_RADIUS(6),
        }) {
            bool is_online = state->conn_status == CONN_STATUS_ONLINE;
            DirUser placeholder = {0};  // Before the first sign-in: our initial, no picture.
            snprintf(placeholder.name, sizeof(placeholder.name), "%s", state->config.user_name);
            avatar_view(state, (self != NULL) ? self : &placeholder, 30.0f, false, frame);
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                             .childGap = 2},
                  .clip = {.horizontal = true}}) {
                const char *label = (self != NULL) ? dir_user_label(self) : state->config.user_name;
                rich_view_inline(state, str_from_cstr(label), FONT_ID_BOLD, THEME_TEXT, frame);
                CLAY({.layout = {.childGap = 5, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                    sidebar_dot(is_online ? THEME_STATUS_OK : THEME_OFFLINE, 7.0f);
                    bool has_status = self != NULL && self->status[0] != '\0';
                    StrSlice line = has_status ? str_from_cstr(self->status)
                                               : ui_frame_format(frame, "@%s", state->config.user_name);
                    rich_view_inline(state, line, FONT_ID_SMALL, THEME_TEXT_DIM, frame);
                }
            }
        }
        CLAY({
            .id = CLAY_ID(SIDEBAR_SETTINGS_ID),
            .layout = {
                .padding = {8, 8, 6, 6},
                .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : THEME_BUTTON_QUIET,
            .cornerRadius = CLAY_CORNER_RADIUS(6),
        }) {
            CLAY_TEXT(CLAY_STRING("Themes"), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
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
        sidebar_channels(state, frame);
        sidebar_footer(state, frame);
    }
}
