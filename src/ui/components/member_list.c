#include "ui/components/member_list.h"

#include "ui/clay_util.h"
#include "ui/theme.h"
#include "ui/view.h"

// Bounds the per-frame element count; the header still shows the full total.
#define MEMBER_LIST_MAX_ROWS 200u

static void member_list_row(const DirUser *user) {
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(26)},
            .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
    }) {
        CLAY({
            .layout = {.sizing = {CLAY_SIZING_FIXED(8), CLAY_SIZING_FIXED(8)}},
            .backgroundColor = user->is_online ? THEME_STATUS_OK : THEME_OFFLINE,
            .cornerRadius = CLAY_CORNER_RADIUS(4),
        }) {}
        CLAY_TEXT(clay_str(str_from_cstr(user->name)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = user->is_online ? THEME_TEXT : THEME_TEXT_DIM,
        }));
    }
}

// One pass over the channel's members showing those whose presence matches;
// returns how many rows were drawn (bounded by `budget`).
static uint32_t member_list_pass(const AppState *state, size_t first, size_t count, bool is_online,
                                 uint32_t budget) {
    uint32_t drawn = 0;
    for (size_t i = first; i < first + count && drawn < budget; i++) {
        const DirUser *user = dir_find_user(&state->dir, state->dir.members[i].user_id);
        if (user != NULL && user->is_online == is_online) {
            member_list_row(user);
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

void member_list_layout(const AppState *state, Arena *frame) {
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, state->active_channel_id, &first);
    CLAY({
        .id = CLAY_ID("MemberList"),
        .layout = {
            .sizing = {CLAY_SIZING_FIXED(THEME_MEMBERS_WIDTH), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_S, THEME_PAD_S, THEME_PAD_M, THEME_PAD_M},
            .childGap = 1,
        },
        .backgroundColor = THEME_SIDEBAR,
        .border = {.color = THEME_DIVIDER, .width = {.left = 1}},
        .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
    }) {
        size_t online = member_list_online_count(state, first, count);
        StrSlice title = ui_frame_format(frame, "MEMBERS  %zu online / %zu", online, count);
        CLAY({.layout = {.padding = {THEME_PAD_M, THEME_PAD_M, 0, THEME_PAD_S}}}) {
            CLAY_TEXT(clay_str(title), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
            }));
        }
        uint32_t drawn = member_list_pass(state, first, count, true, MEMBER_LIST_MAX_ROWS);
        member_list_pass(state, first, count, false, MEMBER_LIST_MAX_ROWS - drawn);
    }
}
