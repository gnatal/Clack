#include "ui/components/navigation/sidebar.h"

#include <stdio.h>

#include "core/i18n.h"
#include "ui/render/clay_util.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/widgets/avatar.h"
#include "ui/components/dialogs/channel_views.h"
#include "ui/components/dialogs/admin_console.h"
#include "ui/components/widgets/icon.h"
#include "ui/components/panels/side_panel.h"
#include "ui/render/rich_view.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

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
    char server_buf[ACCOUNT_ENDPOINT_MAX_BYTES];
    app_server_label(&state->config, server_buf, sizeof(server_buf));
    StrSlice server = (state->workspace.name[0] != '\0')
                          ? ui_frame_format(frame, "%s", state->workspace.name)
                          : ui_frame_format(frame, "%s", server_buf);
    side_panel_header(server, sidebar_status_color(state->conn_status), str_from_cstr(app_status_label(state)));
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

static void sidebar_row_label(const AppState *state, const DirChannel *channel, bool is_active,
                              bool is_strong, Clay_Color row_color, Arena *frame) {
    const DirUser *peer = ui_dm_peer(state, channel);
    StrSlice label = ui_channel_title(state, channel, frame);
    if (channel->dm_peer_id == 0 && !channel->is_group_dm) {
        label = ui_frame_format(frame, "%s %s", channel->is_private ? "[p]" : "#", channel->name);
    }
    if (peer != NULL) {
        side_panel_avatar(state, peer, row_color, frame);
    }
    Clay_Color fg = is_active ? THEME_ROW_ACTIVE_TEXT : (is_strong ? THEME_TEXT : THEME_TEXT_DIM);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}, .clip = {.horizontal = true}}) {
        rich_view_inline(state, label, is_strong ? FONT_ID_BOLD : FONT_ID_BODY, fg, frame);
    }
}

static Clay_Color sidebar_row_bg(const AppState *state, uint32_t index, bool is_active, bool is_dragged) {
    if (is_dragged) {
        return THEME_ROW_HOVER;
    }
    if (is_active) {
        return THEME_ROW_ACTIVE;
    }
    if (!app_sidebar_drag_is_active(state) && Clay_PointerOver(CLAY_IDI(SIDEBAR_ROW_ID, index))) {
        return THEME_ROW_HOVER;
    }
    return THEME_SIDEBAR;
}

static Clay_BorderElementConfig sidebar_row_border(const AppState *state, uint64_t channel_id) {
    if (!app_sidebar_drag_is_active(state)) {
        return (Clay_BorderElementConfig){0};
    }
    const AppSidebarDrag *drag = &state->chan->drag;
    if (drag->drop.kind == SIDEBAR_DROP_BEFORE_ROW && drag->drop.target_channel_id == channel_id) {
        return (Clay_BorderElementConfig){.color = THEME_FOCUS_BORDER, .width = {.top = 2}};
    }
    if (drag->drop.kind == SIDEBAR_DROP_AFTER_ROW && drag->drop.target_channel_id == channel_id) {
        return (Clay_BorderElementConfig){.color = THEME_FOCUS_BORDER, .width = {.bottom = 2}};
    }
    if (drag->channel_id == channel_id) {
        return (Clay_BorderElementConfig){.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)};
    }
    return (Clay_BorderElementConfig){0};
}

static void sidebar_huddle_pill(const AppState *state, uint64_t channel_id, Arena *frame) {
    const AppHuddleRoom *huddle = app_huddle_find_channel(state, channel_id);
    if (huddle == NULL || huddle->count == 0) {
        return;
    }
    CLAY({
        .layout = {.padding = {6, 6, 1, 1}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = THEME_STATUS_OK,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
    }) {
        CLAY_TEXT(clay_str(ui_frame_format(frame, "H:%u", (unsigned)huddle->count)),
                  CLAY_TEXT_CONFIG({
                      .fontId = FONT_ID_SMALL_BOLD,
                      .fontSize = FONT_SIZE_SMALL,
                      .textColor = THEME_PANEL,
                      .wrapMode = CLAY_TEXT_WRAP_NONE,
                  }));
    }
}

static void sidebar_channel_row(const AppState *state, uint32_t index, Arena *frame) {
    const DirChannel *channel = &state->dir.channels[index];
    bool in_alt_view = app_alt_view_is_open(state);
    bool is_active = !in_alt_view && channel->id == state->active_channel_id;
    bool is_dragged = app_sidebar_drag_is_active(state) && state->chan->drag.channel_id == channel->id;
    bool has_unread = channel->unread_count > 0 && !is_active && !channel->is_muted;
    bool has_mention = channel->mention_count > 0 && !is_active;
    bool has_draft = !is_active && app_channel_has_draft_or_outbox(state, channel->id);
    float row_h = side_panel_row_height(state);
    Clay_Color background = sidebar_row_bg(state, index, is_active, is_dragged);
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
        .border = sidebar_row_border(state, channel->id),
    }) {
        sidebar_row_label(state, channel, is_active && !is_dragged, (has_unread || is_active) && !is_dragged,
                          background, frame);
        sidebar_huddle_pill(state, channel->id, frame);
        if (has_draft && !has_unread) {
            sidebar_small_text(str_from_cstr("draft"), THEME_TEXT_DIM);
        }
        if (has_mention) {
            sidebar_badge(channel->mention_count, frame);
        } else if (has_unread) {
            sidebar_badge(channel->unread_count, frame);
        }
    }
}

SidebarChannelInfo *ui_sidebar_channel_infos(const AppState *state, Arena *frame) {
    size_t count = state->dir.channel_count;
    SidebarChannelInfo *infos = arena_alloc_array(frame, (count > 0) ? count : 1u, sizeof(SidebarChannelInfo),
                                                  _Alignof(SidebarChannelInfo));
    if (infos == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        const DirChannel *channel = &state->dir.channels[i];
        infos[i] = (SidebarChannelInfo){
            .id = channel->id,
            .label = ui_channel_title(state, channel, frame),
            .is_direct = channel->dm_peer_id != 0 || channel->is_group_dm,
            .has_unread = channel->unread_count > 0 || channel->mention_count > 0,
            .is_active = channel->id == state->active_channel_id,
            .last_activity_ms = (channel->last_message_id > (uint64_t)INT64_MAX) ? INT64_MAX
                                                                                : (int64_t)channel->last_message_id,
        };
    }
    return infos;
}

static uint32_t sidebar_group_param(const SidebarLayout *layout, const SidebarGroup *group) {
    uint32_t section_index = 0;
    for (uint32_t i = 0; i < layout->section_count; i++) {
        if (layout->sections[i].id == group->section_id) {
            section_index = i;
        }
    }
    return ((uint32_t)group->kind << 8) | section_index;
}

static void sidebar_group_header(const AppState *state, const SidebarLayout *layout, const SidebarGroup *group,
                                 Arena *frame) {
    Clay_ElementId id = CLAY_IDI(CHANNEL_ACTION_ID,
                                 channel_action_index(CH_ACT_GROUP_TOGGLE, sidebar_group_param(layout, group)));
    bool is_dragging = app_sidebar_drag_is_active(state);
    bool is_drop = is_dragging && state->chan->drag.drop.kind == SIDEBAR_DROP_INTO_GROUP &&
                   state->chan->drag.drop.group_kind == group->kind &&
                   state->chan->drag.drop.section_id == group->section_id;
    bool is_hover = !is_dragging && Clay_PointerOver(id);
    Clay_BorderElementConfig border = is_drop
                                          ? (Clay_BorderElementConfig){.color = THEME_FOCUS_BORDER,
                                                                       .width = CLAY_BORDER_OUTSIDE(1)}
                                          : (Clay_BorderElementConfig){0};
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY({.id = id,
              .layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .padding = {THEME_PAD_M, THEME_PAD_S, 8, 4},
                         .childGap = 5, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .backgroundColor = (is_drop || is_hover) ? THEME_ROW_HOVER : THEME_SIDEBAR,
              .cornerRadius = CLAY_CORNER_RADIUS(4),
              .border = border}) {
            icon_view(group->is_collapsed ? UI_ICON_CHEVRON_RIGHT : UI_ICON_CHEVRON_DOWN, 12.0f, THEME_TEXT_DIM,
                      frame);
            sidebar_small_text(str_from_cstr(group->title), THEME_TEXT_DIM);
        }
        if (group->kind == SIDEBAR_GROUP_CHANNELS && !app_is_guest(state)) {
            side_panel_plus_button(SIDEBAR_NEW_CHANNEL_ID);
        } else if (group->kind == SIDEBAR_GROUP_DIRECT) {
            side_panel_plus_button(SIDEBAR_NEW_DM_ID);
        }
    }
}

static void sidebar_groups(const AppState *state, Arena *frame) {
    if (state->chan == NULL) {
        return;
    }
    SidebarChannelInfo *infos = ui_sidebar_channel_infos(state, frame);
    SidebarView *view = arena_alloc(frame, sizeof(SidebarView), _Alignof(SidebarView));
    if (infos == NULL || view == NULL) {
        return;
    }
    const SidebarLayout *layout = &state->chan->layout;
    sidebar_build_view(layout, infos, state->dir.channel_count, view);
    for (uint32_t g = 0; g < view->group_count; g++) {
        const SidebarGroup *group = &view->groups[g];
        sidebar_group_header(state, layout, group, frame);
        for (uint32_t r = 0; r < group->count && !group->is_collapsed; r++) {
            sidebar_channel_row(state, view->rows[group->first + r], frame);
        }
    }
}

static void sidebar_channel_action_row(ChannelAction action, UiIconKind icon, const char *label, Arena *frame) {
    Clay_ElementId id = CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(action, 0));
    side_panel_nav_row(id, icon, label, false, false, 0, frame);
}

static void sidebar_part16_controls(const AppState *state, Arena *frame) {
    if (!app_is_guest(state)) {
        sidebar_channel_action_row(CH_ACT_BROWSE_OPEN, UI_ICON_SEARCH, "Browse channels", frame);
        sidebar_channel_action_row(CH_ACT_GROUP_DM_OPEN, UI_ICON_PEOPLE, "New group DM", frame);
    }
    sidebar_channel_action_row(CH_ACT_SECTIONS_OPEN, UI_ICON_SECTIONS, "Edit sections", frame);
}

static void sidebar_unreads_row(const AppState *state, Arena *frame) {
    uint32_t total = app_unread_total(state);
    side_panel_nav_row(CLAY_ID(SIDEBAR_UNREADS_ID), UI_ICON_UNREADS, "All Unreads", state->prod.is_unreads_open,
                       total > 0, total, frame);
}

static void sidebar_later_rows(const AppState *state, Arena *frame) {
    if (state->prod.b == NULL) {
        return;
    }
    uint32_t later_cnt = bookmarks_count_by_status(&state->prod.b->bookmarks, BOOKMARK_IN_PROGRESS) +
                         reminders_count_active(&state->prod.b->reminders);
    side_panel_nav_row(CLAY_ID(SIDEBAR_LATER_ID), UI_ICON_BOOKMARK, TR("Later"), state->prod.b->is_later_view_open,
                       later_cnt > 0, later_cnt, frame);
    uint32_t sched_cnt = (uint32_t)state->prod.b->scheduled_count;
    side_panel_nav_row(CLAY_ID(SIDEBAR_SCHEDULED_ID), UI_ICON_PLANE, TR("Scheduled"),
                       state->prod.b->is_scheduled_view_open, false, sched_cnt, frame);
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
        side_panel_nav_row(CLAY_ID(SIDEBAR_THREADS_ID), UI_ICON_THREAD, TR("Threads"), state->threads_view.is_active,
                           false, 0, frame);
        account_sidebar_activity_row(state, frame);
        sidebar_unreads_row(state, frame);
        sidebar_later_rows(state, frame);
        sidebar_part16_controls(state, frame);
        sidebar_groups(state, frame);
        if (!sidebar_has_dms(state)) {
            sidebar_hint(str_from_cstr(TR("Click someone in the member list, or +, to message them.")));
        }
    }
}

static StrSlice sidebar_self_status(const AppState *state, const DirUser *self, Arena *frame) {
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

static void sidebar_footer_tools(const AppState *state, Arena *frame) {
    if (app_is_admin(state)) {
        Clay_ElementId admin_id = CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(ADM_ACT_OPEN, 0));
        IconTool admin_tool = {.icon = UI_ICON_SLIDERS, .tooltip = str_from_cstr(TR("Admin Console")),
                               .is_tip_above = true};
        icon_tool(admin_id, &admin_tool, frame);
    }
    Clay_ElementId status_id = CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(ACCT_ACT_STATUS_OPEN, 0));
    IconTool status_tool = {.icon = UI_ICON_SMILE, .tooltip = str_from_cstr(TR("Set status")), .is_tip_above = true};
    icon_tool(status_id, &status_tool, frame);
    IconTool prefs_tool = {.icon = UI_ICON_GEAR, .tooltip = str_from_cstr(TR("Preferences & themes")),
                           .is_tip_above = true};
    icon_tool(CLAY_ID(SIDEBAR_SETTINGS_ID), &prefs_tool, frame);
}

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
        Clay_ElementId profile_id = CLAY_ID(SIDEBAR_PROFILE_ID);
        CLAY({
            .id = profile_id,
            .layout = {
                .sizing = {.width = CLAY_SIZING_GROW(0)},
                .padding = {THEME_PAD_S, THEME_PAD_S, THEME_PAD_S, THEME_PAD_S},
                .childGap = 8,
                .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = Clay_PointerOver(profile_id) ? THEME_ROW_HOVER : THEME_SIDEBAR,
            .cornerRadius = CLAY_CORNER_RADIUS(6),
        }) {
            bool is_online = state->conn_status == CONN_STATUS_ONLINE;
            DirUser placeholder = {0};
            snprintf(placeholder.name, sizeof(placeholder.name), "%s", state->config.user_name);
            avatar_view(state, (self != NULL) ? self : &placeholder, 30.0f, false, frame);
            CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                             .childGap = 2},
                  .clip = {.horizontal = true}}) {
                const char *label = (self != NULL) ? dir_user_label(self) : state->config.user_name;
                rich_view_inline(state, str_from_cstr(label), FONT_ID_BOLD, THEME_TEXT, frame);
                CLAY({.layout = {.childGap = 5, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
                    Clay_Color dot = is_online ? account_presence_color(app_presence_effective(state))
                                               : THEME_OFFLINE;
                    sidebar_dot(dot, 7.0f);
                    StrSlice line = sidebar_self_status(state, self, frame);
                    rich_view_inline(state, line, FONT_ID_SMALL, THEME_TEXT_DIM, frame);
                }
            }
        }
        sidebar_footer_tools(state, frame);
    }
}

void sidebar_layout(const AppState *state, Arena *frame) {
    bool is_rtl = i18n_active_is_rtl();
    CLAY({
        .id = CLAY_ID("Sidebar"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(THEME_SIDEBAR_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER,
                   .width = is_rtl ? (Clay_BorderWidth){.left = 1} : (Clay_BorderWidth){.right = 1}},
    }) {
        sidebar_header(state, frame);
        sidebar_channels(state, frame);
        if (state->rail.count == 0) {
            sidebar_footer(state, frame);
        }
    }
}

bool ui_sidebar_is_over_row(uint32_t dir_index) {
    return Clay_PointerOver(CLAY_IDI(SIDEBAR_ROW_ID, dir_index));
}

bool ui_sidebar_bounds(float *out_left, float *out_right, float *out_top, float *out_bottom) {
    Clay_ElementData list = Clay_GetElementData(CLAY_ID("ChannelList"));
    if (!list.found) {
        return false;
    }
    if (out_left != NULL) {
        *out_left = list.boundingBox.x;
    }
    if (out_right != NULL) {
        *out_right = list.boundingBox.x + list.boundingBox.width;
    }
    if (out_top != NULL) {
        *out_top = list.boundingBox.y;
    }
    if (out_bottom != NULL) {
        *out_bottom = list.boundingBox.y + list.boundingBox.height;
    }
    return true;
}

bool ui_sidebar_scroll_by(float dy) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(CLAY_ID("ChannelList"));
    if (!data.found || data.scrollPosition == NULL) {
        return false;
    }
    float max_scroll = data.contentDimensions.height - data.scrollContainerDimensions.height;
    if (max_scroll < 0.0f) {
        max_scroll = 0.0f;
    }
    float current = -data.scrollPosition->y;
    float next = current + dy;
    if (next < 0.0f) {
        next = 0.0f;
    }
    if (next > max_scroll) {
        next = max_scroll;
    }
    if (next == current) {
        return false;
    }
    data.scrollPosition->y = -next;
    return true;
}

static bool sidebar_channel_in_group(const SidebarLayout *layout, uint64_t channel_id, bool is_direct,
                                     const SidebarGroup *group) {
    bool is_starred = sidebar_is_starred(layout, channel_id);
    uint32_t section = sidebar_section_of(layout, channel_id);
    switch (group->kind) {
    case SIDEBAR_GROUP_STARRED:  return is_starred;
    case SIDEBAR_GROUP_SECTION:  return !is_starred && section == group->section_id;
    case SIDEBAR_GROUP_CHANNELS: return !is_starred && section == 0 && !is_direct;
    case SIDEBAR_GROUP_DIRECT:   return !is_starred && section == 0 && is_direct;
    }
    return false;
}

static bool sidebar_drop_hit_header(const AppState *state, const SidebarLayout *layout, const SidebarView *view,
                                    const SidebarGroup *group, uint64_t dragged_id, bool is_direct, float y,
                                    SidebarDropTarget *out) {
    Clay_ElementId id = CLAY_IDI(CHANNEL_ACTION_ID,
                                 channel_action_index(CH_ACT_GROUP_TOGGLE, sidebar_group_param(layout, group)));
    Clay_ElementData data = Clay_GetElementData(id);
    if (!data.found || y < data.boundingBox.y || y >= data.boundingBox.y + data.boundingBox.height) {
        return false;
    }
    if (!sidebar_channel_in_group(layout, dragged_id, is_direct, group)) {
        *out = (SidebarDropTarget){
            .kind = SIDEBAR_DROP_INTO_GROUP,
            .group_kind = group->kind,
            .section_id = group->section_id,
        };
        return true;
    }
    if (!group->is_collapsed && group->count > 0) {
        uint64_t first_id = state->dir.channels[view->rows[group->first]].id;
        if (first_id != dragged_id) {
            *out = (SidebarDropTarget){
                .kind = SIDEBAR_DROP_BEFORE_ROW,
                .target_channel_id = first_id,
                .group_kind = group->kind,
                .section_id = group->section_id,
            };
        }
    }
    return true;
}

static void sidebar_drop_for_row(const AppState *state, const SidebarView *view, const SidebarGroup *group,
                                 uint32_t r, uint64_t dragged_id, float y, Clay_BoundingBox b,
                                 SidebarDropTarget *out) {
    uint64_t row_id = state->dir.channels[view->rows[group->first + r]].id;
    if (y < b.y + b.height * 0.5f) {
        if (row_id != dragged_id &&
            (r == 0 || state->dir.channels[view->rows[group->first + r - 1u]].id != dragged_id)) {
            *out = (SidebarDropTarget){
                .kind = SIDEBAR_DROP_BEFORE_ROW,
                .target_channel_id = row_id,
                .group_kind = group->kind,
                .section_id = group->section_id,
            };
        }
        return;
    }
    if (r + 1u < group->count) {
        uint64_t next_id = state->dir.channels[view->rows[group->first + r + 1u]].id;
        if (row_id != dragged_id && next_id != dragged_id) {
            *out = (SidebarDropTarget){
                .kind = SIDEBAR_DROP_BEFORE_ROW,
                .target_channel_id = next_id,
                .group_kind = group->kind,
                .section_id = group->section_id,
            };
        }
        return;
    }
    if (row_id != dragged_id) {
        *out = (SidebarDropTarget){
            .kind = SIDEBAR_DROP_AFTER_ROW,
            .target_channel_id = row_id,
            .group_kind = group->kind,
            .section_id = group->section_id,
        };
    }
}

static bool sidebar_drop_hit_rows(const AppState *state, const SidebarView *view, const SidebarGroup *group,
                                  uint64_t dragged_id, float y, SidebarDropTarget *out) {
    if (group->is_collapsed) {
        return false;
    }
    for (uint32_t r = 0; r < group->count; r++) {
        uint32_t dir_idx = view->rows[group->first + r];
        Clay_ElementData data = Clay_GetElementData(CLAY_IDI(SIDEBAR_ROW_ID, dir_idx));
        if (!data.found) {
            continue;
        }
        Clay_BoundingBox b = data.boundingBox;
        if (y >= b.y - 1.0f && y <= b.y + b.height) {
            sidebar_drop_for_row(state, view, group, r, dragged_id, y, b, out);
            return true;
        }
    }
    return false;
}

static void sidebar_drop_hit_tail(const AppState *state, const SidebarView *view, uint64_t dragged_id, bool is_direct,
                                  float y, SidebarDropTarget *out) {
    if (view->group_count == 0) {
        return;
    }
    const SidebarGroup *last = &view->groups[view->group_count - 1u];
    if (!sidebar_group_accepts_channel(last->kind, is_direct) || last->is_collapsed || last->count == 0) {
        return;
    }
    uint32_t dir_idx = view->rows[last->first + last->count - 1u];
    Clay_ElementData data = Clay_GetElementData(CLAY_IDI(SIDEBAR_ROW_ID, dir_idx));
    if (!data.found || y <= data.boundingBox.y + data.boundingBox.height) {
        return;
    }
    uint64_t row_id = state->dir.channels[dir_idx].id;
    if (row_id != dragged_id) {
        *out = (SidebarDropTarget){
            .kind = SIDEBAR_DROP_AFTER_ROW,
            .target_channel_id = row_id,
            .group_kind = last->kind,
            .section_id = last->section_id,
        };
    }
}

SidebarDropTarget ui_sidebar_drop_hit(const AppState *state, uint64_t dragged_id, float x, float y, Arena *frame) {
    SidebarDropTarget target = {0};
    if (state->chan == NULL || frame == NULL || dragged_id == 0) {
        return target;
    }
    const DirChannel *dragged = dir_find_channel(&state->dir, dragged_id);
    float left = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
    if (dragged == NULL || !ui_sidebar_bounds(&left, &right, &top, &bottom) ||
        x < left || x > right || y < top || y > bottom) {
        return target;
    }
    size_t mark = frame->used;
    SidebarChannelInfo *infos = ui_sidebar_channel_infos(state, frame);
    SidebarView *view = arena_alloc(frame, sizeof(SidebarView), _Alignof(SidebarView));
    if (infos == NULL || view == NULL) {
        frame->used = mark;
        return target;
    }
    const SidebarLayout *layout = &state->chan->layout;
    sidebar_build_view(layout, infos, state->dir.channel_count, view);
    bool is_direct = dragged->dm_peer_id != 0 || dragged->is_group_dm;
    for (uint32_t g = 0; g < view->group_count; g++) {
        const SidebarGroup *group = &view->groups[g];
        if (!sidebar_group_accepts_channel(group->kind, is_direct)) {
            continue;
        }
        if (sidebar_drop_hit_header(state, layout, view, group, dragged_id, is_direct, y, &target) ||
            sidebar_drop_hit_rows(state, view, group, dragged_id, y, &target)) {
            frame->used = mark;
            return target;
        }
    }
    sidebar_drop_hit_tail(state, view, dragged_id, is_direct, y, &target);
    frame->used = mark;
    return target;
}
