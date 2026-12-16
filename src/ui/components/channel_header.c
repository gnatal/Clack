#include "ui/components/channel_header.h"

#include "ui/clay_util.h"
#include "ui/components/account_views.h"
#include "ui/components/admin_console.h"
#include "ui/components/avatar.h"
#include "ui/components/channel_views.h"
#include "ui/components/icon.h"
#include "ui/rich_view.h"
#include "ui/theme.h"
#include "ui/view.h"

static void channel_header_small(StrSlice text) {
    if (text.len == 0) {
        return;
    }
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = FONT_ID_SMALL,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = THEME_TEXT_DIM,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    }));
}

static void channel_header_button(const char *id, const char *label, bool is_primary) {
    Clay_Color idle = is_primary ? THEME_BUTTON : THEME_BUTTON_QUIET;
    Clay_Color hover = is_primary ? THEME_BUTTON_HOVER : THEME_ROW_HOVER;
    CLAY({
        .id = Clay_GetElementId(clay_str(str_from_cstr(id))),
        .layout = {.padding = {8, 8, 5, 5}},
        .backgroundColor = Clay_Hovered() ? hover : idle,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(label)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = is_primary ? THEME_TEXT_ON_ACCENT : THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

// Header actions are bare icons with tooltips (agents.md: icons over buttons).
// Part 14A: pin icon with the pin count; highlighted while the panel is open.
static void channel_header_pins_tool(const AppState *state, const DirChannel *channel, Arena *frame) {
    uint32_t count = pins_count_in(&state->prod.pins, channel->id);
    StrSlice text = (count > 0) ? ui_frame_format(frame, "%u", (unsigned)count) : (StrSlice){0};
    IconTool tool = {.icon = UI_ICON_PIN, .text = text, .tooltip = str_from_cstr("Pinned messages"),
                     .is_active = state->prod.is_pins_open};
    icon_tool(CLAY_ID(CHANNEL_HEADER_PINS_ID), &tool, frame);
}

// Calls, devices and search: the tools that do not need a channel.
static void channel_header_call_tools(const AppState *state, bool can_call, Arena *frame) {
    IconTool tool = {0};
    const DirChannel *ch = app_active_channel(state);
    if (state->has_account && ch != NULL && ch->dm_peer_id != state->self_user_id) {
        const AppHuddleRoom *room = app_huddle_find_channel(state, ch->id);
        bool in_this = state->huddle.is_joined && state->huddle.channel_id == ch->id;
        StrSlice htext = (room != NULL && room->count > 0)
                             ? ui_frame_format(frame, "Huddle (%u)", (unsigned)room->count)
                             : str_from_cstr(in_this ? "In Huddle" : "Huddle");
        tool = (IconTool){.icon = UI_ICON_PHONE, .text = htext,
                          .tooltip = str_from_cstr("Start or join channel huddle"),
                          .is_active = in_this || (room != NULL && room->count > 0)};
        icon_tool(CLAY_ID(CHANNEL_HEADER_HUDDLE_ID), &tool, frame);
    }
    if (can_call) {
        tool = (IconTool){.icon = UI_ICON_PHONE, .tooltip = str_from_cstr("Start a call")};
        icon_tool(CLAY_ID(CHANNEL_HEADER_CALL_ID), &tool, frame);
        tool = (IconTool){.icon = UI_ICON_VIDEO, .tooltip = str_from_cstr("Start a video call")};
        icon_tool(CLAY_ID(CHANNEL_HEADER_VIDEO_ID), &tool, frame);
    }
    if (state->has_account && state->call.state == CALL_STATE_IDLE) {
        tool = (IconTool){.icon = UI_ICON_SLIDERS, .tooltip = str_from_cstr("Microphone, speaker & camera")};
        icon_tool(CLAY_ID(CHANNEL_HEADER_DEVICES_ID), &tool, frame);
    }
    if (state->has_account) {
        tool = (IconTool){.icon = UI_ICON_SEARCH, .tooltip = str_from_cstr("Search (Cmd/Ctrl+F)")};
        icon_tool(CLAY_ID(CHANNEL_HEADER_SEARCH_ID), &tool, frame);
    }
}

// Members (with their count) and Invite, for channels only.
static void channel_header_member_tools(const AppState *state, const DirChannel *channel, Arena *frame) {
    if (channel->dm_peer_id != 0) {
        return;
    }
    size_t first = 0;
    size_t members = dir_channel_members(&state->dir, channel->id, &first);
    IconTool tool = {.icon = UI_ICON_PEOPLE, .text = ui_frame_format(frame, "%zu", members),
                     .tooltip = str_from_cstr("Members")};
    icon_tool(CLAY_ID(CHANNEL_HEADER_MEMBERS_ID), &tool, frame);
    // DMs stay between two people; group DMs are fixed; guests invite nobody.
    if (!channel->is_group_dm && !app_is_guest(state)) {
        tool = (IconTool){.icon = UI_ICON_PLUS, .text = str_from_cstr("Invite"),
                          .tooltip = str_from_cstr("Invite people to this channel")};
        icon_tool(CLAY_ID(CHANNEL_HEADER_INVITE_ID), &tool, frame);
    }
}

// Channel name and member count, stacked.
static void channel_header_title(const AppState *state, const DirChannel *channel, Arena *frame) {
    size_t first = 0;
    size_t members = dir_channel_members(&state->dir, channel->id, &first);
    CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 1}}) {
        // Part 16: private channels say so (a lock is text here: no icon font glyph).
        rich_view_inline(state,
                         ui_frame_format(frame, "%s %s%s", channel->is_private ? "[private]" : "#", channel->name,
                                         channel->is_archived ? "  (archived: read-only)" : ""),
                         FONT_ID_BOLD, THEME_TEXT, frame);
        // Part 10: every #channel is end-to-end encrypted with Sender Keys.
        if (channel->topic[0] != '\0') {
            rich_view_inline(state, ui_frame_format(frame, "%zu  -  %s", members, channel->topic), FONT_ID_SMALL,
                             THEME_TEXT_DIM, frame);
        } else {
            channel_header_small(ui_frame_format(frame, "%zu member%s  -  end-to-end encrypted", members,
                                                 (members == 1) ? "" : "s"));
        }
    }
}

// Direct messages: the person's avatar and name, then their status (or
// their @name and presence).
static void channel_header_dm_title(const AppState *state, const DirChannel *channel, Arena *frame) {
    const DirUser *peer = ui_dm_peer(state, channel);
    CLAY({.layout = {.childGap = THEME_PAD_S + 2, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        if (peer != NULL) {
            avatar_view(state, peer, 30.0f, false, frame);
        }
        CLAY({.layout = {.layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = 1}}) {
            CLAY({.layout = {.childGap = 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                rich_view_inline(state, ui_channel_title(state, channel, frame), FONT_ID_BOLD,
                                 THEME_TEXT, frame);
                if (peer != NULL && peer->e2ee_key_changed) {
                    CLAY({.layout = {.padding = {6, 6, 2, 2}},
                          .backgroundColor = THEME_STATUS_ERROR,
                          .cornerRadius = CLAY_CORNER_RADIUS(4)}) {
                        CLAY_TEXT(clay_str(str_from_cstr("KEY CHANGED")), CLAY_TEXT_CONFIG({
                            .fontId = FONT_ID_SMALL_BOLD,
                            .fontSize = FONT_SIZE_SMALL,
                            .textColor = THEME_TEXT_ON_ACCENT,
                            .wrapMode = CLAY_TEXT_WRAP_NONE,
                        }));
                    }
                } else if (peer != NULL && peer->has_e2ee_key && state->e2ee.has_identity) {
                    CLAY({.layout = {.padding = {6, 6, 2, 2}},
                          .backgroundColor = THEME_BUTTON_QUIET,
                          .cornerRadius = CLAY_CORNER_RADIUS(4)}) {
                        CLAY_TEXT(clay_str(str_from_cstr("E2EE")), CLAY_TEXT_CONFIG({
                            .fontId = FONT_ID_SMALL_BOLD,
                            .fontSize = FONT_SIZE_SMALL,
                            .textColor = THEME_STATUS_OK,
                            .wrapMode = CLAY_TEXT_WRAP_NONE,
                        }));
                    }
                }
            }
            // No `return` in here: CLAY() blocks must run to their end.
            if (peer != NULL && peer->status[0] != '\0') {
                rich_view_inline(state, str_from_cstr(peer->status), FONT_ID_SMALL, THEME_TEXT_DIM, frame);
            } else if (peer != NULL) {
                channel_header_small(
                    ui_frame_format(frame, "@%s  -  %s", peer->name, peer->is_online ? "online" : "offline"));
            }
        }
    }
}

void channel_header_layout(const AppState *state, Arena *frame) {
    const DirChannel *channel = app_active_channel(state);
    CLAY({
        .id = CLAY_ID("ChannelHeader"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(THEME_HEADER_HEIGHT)},
            .padding = {THEME_PAD_M, THEME_PAD_M, 0, 0},
            .childGap = THEME_PAD_S,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        // Clipped GROW container so long titles shrink instead of pushing the
        // action buttons and member list past the window edge.
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .clip = {.horizontal = true}}) {
            if (channel != NULL && (channel->dm_peer_id != 0 || channel->is_group_dm)) {
                channel_header_dm_title(state, channel, frame);
            } else if (channel != NULL) {
                channel_header_title(state, channel, frame);
            } else {
                channel_header_small(str_from_cstr("Waiting for channels from the server..."));
            }
        }
        // The hub link's session code is not shown here: it looked like the DM
        // safety number, and the hub's pinned identity (sign-in dialog) is
        // what actually authenticates the link.
        bool can_call = channel != NULL && state->conn_status == CONN_STATUS_ONLINE &&
                        state->call.state == CALL_STATE_IDLE &&
                        channel->dm_peer_id != state->self_user_id;
        if (channel != NULL) {
            admin_compliance_badge(state, frame);  // Part 21: permanent while the mode is on.
        }
        CLAY({.layout = {.childGap = 2, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
            channel_header_call_tools(state, can_call, frame);
            if (channel != NULL) {
                channel_header_part16_buttons(state, channel, frame);  // Star, Details, Docs.
                channel_header_pins_tool(state, channel, frame);
                account_header_notify_button(state, channel, frame);  // Part 15: per-channel level, mute.
                channel_header_member_tools(state, channel, frame);
            }
        }
    }
}

void channel_header_notice_layout(const AppState *state) {
    if (state->notice[0] == '\0') {
        return;
    }
    CLAY({
        .id = CLAY_ID("ChannelNoticeBar"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_M, THEME_PAD_M, 5, 5},
        },
        .backgroundColor = THEME_PANEL,
        .border = {.color = THEME_DIVIDER, .width = {.bottom = 1}},
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(state->notice)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT_DIM,
            .wrapMode = CLAY_TEXT_WRAP_WORDS,
        }));
    }
}

void channel_header_e2ee_banner_layout(const AppState *state, Arena *frame) {
    const DirChannel *channel = app_active_channel(state);
    const DirUser *peer = ui_dm_peer(state, channel);
    if (peer == NULL || !peer->e2ee_key_changed) {
        return;
    }
    CLAY({
        .id = CLAY_ID("E2eeKeyWarningBanner"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_S, THEME_PAD_S},
            .childGap = THEME_PAD_M,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = (Clay_Color){120, 32, 36, 255},
        .border = {.color = THEME_STATUS_ERROR, .width = {.bottom = 1}},
    }) {
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            StrSlice msg = ui_frame_format(
                frame,
                "SECURITY WARNING: @%s's E2EE identity key changed. Verify their Safety Number "
                "in the DM info pane before accepting.",
                peer->name);
            CLAY_TEXT(clay_str(msg), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT,
            }));
        }
        channel_header_button(CHANNEL_HEADER_TRUST_KEY_ID, "Accept New Key", true);
    }
}
