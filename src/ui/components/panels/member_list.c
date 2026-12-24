#include "ui/components/panels/member_list.h"

#include "core/i18n.h"
#include "ui/components/panels/side_panel.h"
#include "ui/render/rich_view.h"
#include "ui/theme/theme.h"
#include "ui/render/view.h"

#define MEMBER_LIST_MAX_ROWS 200u

static void member_list_row(const AppState *state, const DirUser *user, Arena *frame) {
    uint32_t index = (uint32_t)(user - state->dir.users);
    Clay_ElementId id = CLAY_IDI(MEMBER_LIST_ROW_ID, index);
    Clay_Color background = Clay_PointerOver(id) ? THEME_ROW_HOVER : THEME_SIDEBAR;
    CLAY({
        .id = id,
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(side_panel_row_height(state))},
            .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = background,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        side_panel_avatar(state, user, background, frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .childGap = 6,
                         .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
              .clip = {.horizontal = true}}) {
            Clay_Color color = user->is_online ? THEME_TEXT : THEME_TEXT_DIM;
            rich_view_inline(state, str_from_cstr(dir_user_label(user)), FONT_ID_BODY, color, frame);
            if (user->is_bot) {
                rich_view_inline(state, str_from_cstr(TR("BOT")), FONT_ID_SMALL_BOLD, THEME_LINK, frame);
            }
            if (user->status[0] != '\0') {
                rich_view_inline(state, str_from_cstr(user->status), FONT_ID_SMALL, THEME_TEXT_DIM, frame);
            }
        }
    }
}

static uint32_t member_list_pass(const AppState *state, size_t first, size_t count, bool is_online,
                                 uint32_t budget, Arena *frame) {
    uint32_t drawn = 0;
    for (size_t i = first; i < first + count && drawn < budget; i++) {
        const DirUser *user = dir_find_user(&state->dir, state->dir.members[i].user_id);
        if (user != NULL && user->is_online == is_online) {
            member_list_row(state, user, frame);
            drawn++;
        }
    }
    return drawn;
}

static size_t member_list_online_count(const AppState *state, size_t first, size_t count) {
    size_t online = 0;
    for (size_t i = first; i < first + count; i++) {
        const DirUser *user = dir_find_user(&state->dir, state->dir.members[i].user_id);
        if (user != NULL && user->is_online) {
            online++;
        }
    }
    return online;
}

static uint32_t member_list_section(const AppState *state, size_t first, size_t count, bool is_online,
                                    size_t total, uint32_t budget, Arena *frame) {
    if (total == 0 || budget == 0) {
        return 0;
    }
    StrSlice title = ui_frame_format(frame, "%s  \u2014  %zu", is_online ? "ONLINE" : "OFFLINE", total);
    side_panel_section_title(title, NULL);
    return member_list_pass(state, first, count, is_online, budget, frame);
}

void member_list_layout(const AppState *state, Arena *frame) {
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, state->active_channel_id, &first);
    size_t online = member_list_online_count(state, first, count);
    CLAY({
        .id = CLAY_ID("MemberList"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(THEME_MEMBERS_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER,
                   .width = i18n_active_is_rtl() ? (Clay_BorderWidth){.right = 1} : (Clay_BorderWidth){.left = 1}},
    }) {
        side_panel_header(str_from_cstr(TR("Members")),
                          online > 0 ? THEME_STATUS_OK : THEME_OFFLINE,
                          ui_frame_format(frame, "%zu online  \u00b7  %zu total", online, count));
        CLAY({
            .id = CLAY_ID("MemberListBody"),
            .layout = {
                .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                .layoutDirection = CLAY_TOP_TO_BOTTOM,
                .padding = {THEME_PAD_S, THEME_PAD_S, THEME_PAD_S, THEME_PAD_S},
                .childGap = 1,
            },
            .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
        }) {
            uint32_t drawn = member_list_section(state, first, count, true, online, MEMBER_LIST_MAX_ROWS, frame);
            member_list_section(state, first, count, false, count - online, MEMBER_LIST_MAX_ROWS - drawn, frame);
        }
    }
}
