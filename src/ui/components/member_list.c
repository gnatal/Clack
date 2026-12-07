#include "ui/components/member_list.h"

#include "ui/clay_util.h"
#include "ui/components/avatar.h"
#include "ui/theme.h"
#include "ui/view.h"

// Bounds the per-frame element count; the header still shows the full total.
#define MEMBER_LIST_MAX_ROWS 200u

static void member_list_line(StrSlice text, uint16_t font, Clay_Color color) {
    CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
        .fontId = font,
        .fontSize = FONT_SIZE_SMALL,
        .textColor = color,
        .wrapMode = CLAY_TEXT_WRAP_NONE,
    }));
}

// Avatar with a presence dot, the display name (or @name) and the status.
// Clicking it opens the direct messages with that person.
static void member_list_row(const AppState *state, const DirUser *user, Arena *frame) {
    // Directory index: DIR_MAX_USERS (4096) fits the id offset.
    uint32_t index = (uint32_t)(user - state->dir.users);
    CLAY({
        .id = CLAY_IDI(MEMBER_LIST_ROW_ID, index),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(36)},
            .padding = {THEME_PAD_M, THEME_PAD_S, 0, 0},
            .childGap = 8,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : THEME_SIDEBAR,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        CLAY({
            .layout = {.sizing = {CLAY_SIZING_FIXED(8), CLAY_SIZING_FIXED(8)}},
            .backgroundColor = user->is_online ? THEME_STATUS_OK : THEME_OFFLINE,
            .cornerRadius = CLAY_CORNER_RADIUS(4),
        }) {}
        avatar_view(state, user, 26.0f, false, frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                         .childGap = 1},
              .clip = {.horizontal = true}}) {
            Clay_Color color = user->is_online ? THEME_TEXT : THEME_TEXT_DIM;
            member_list_line(str_from_cstr(dir_user_label(user)), FONT_ID_BODY, color);
            if (user->status[0] != '\0') {
                member_list_line(str_from_cstr(user->status), FONT_ID_SMALL, THEME_TEXT_DIM);
            }
        }
    }
}

// One pass over the channel's members showing those whose presence matches;
// returns how many rows were drawn (bounded by `budget`).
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
        uint32_t drawn = member_list_pass(state, first, count, true, MEMBER_LIST_MAX_ROWS, frame);
        member_list_pass(state, first, count, false, MEMBER_LIST_MAX_ROWS - drawn, frame);
    }
}
