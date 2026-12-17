#include "ui/components/member_list.h"

#include <string.h>

#include "core/i18n.h"
#include "ui/clay_util.h"
#include "ui/components/side_panel.h"
#include "ui/rich_view.h"
#include "ui/theme.h"
#include "ui/view.h"

// Bounds the per-frame element count; the header still shows the full total.
#define MEMBER_LIST_MAX_ROWS 200u

// Same row as a DM in the left sidebar: avatar with a presence dot cut into
// it, the display name (or @name), and the status in the remaining width.
// Clicking it opens the direct messages with that person.
static void member_list_row(const AppState *state, const DirUser *user, Arena *frame) {
    // Directory index: DIR_MAX_USERS (4096) fits the id offset.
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
            if (user->status[0] != '\0') {
                rich_view_inline(state, str_from_cstr(user->status), FONT_ID_SMALL, THEME_TEXT_DIM, frame);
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

// The 60-digit safety number ("ddddd ddddd ... ", 12 groups) as 4 rows of 3
// groups, so each row (17 chars) fits the narrow side panel.
static void member_list_safety_rows(const char *safety, Arena *frame) {
    const size_t group_chars = 6u;  // 5 digits + separator.
    const size_t groups_per_row = 3u;
    size_t total = strlen(safety);
    CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)},
                     .layoutDirection = CLAY_TOP_TO_BOTTOM,
                     .childGap = 2}}) {
        for (size_t start = 0; start < total; start += group_chars * groups_per_row) {
            size_t len = total - start;
            if (len > group_chars * groups_per_row - 1u) {
                len = group_chars * groups_per_row - 1u;
            }
            StrSlice line = ui_frame_format(frame, "%.*s", (int)len, safety + start);
            CLAY_TEXT(clay_str(line), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
        }
    }
}

// Part 9: DM info pane card showing comparable 60-digit Safety Number and
// Ed25519 key verification status. Do not set .clip.horizontal on the card:
// Clay treats horizontal clip as a scroll container and stops wrapping text.
static void member_list_dm_e2ee_info(const AppState *state, const DirChannel *channel,
                                     Arena *frame) {
    const DirUser *peer = ui_dm_peer(state, channel);
    if (peer == NULL) {
        return;
    }
    char safety[E2EE_SAFETY_NUMBER_CHARS] = {0};
    bool has_safety = app_e2ee_dm_safety_number(state, peer->id, safety);

    CLAY({
        .id = CLAY_ID("DmE2eeInfoCard"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_M, THEME_PAD_M},
            .childGap = 6,
        },
        .backgroundColor = THEME_PANEL,
        .cornerRadius = CLAY_CORNER_RADIUS(8),
        .border = {
            .color = peer->e2ee_key_changed ? THEME_STATUS_ERROR : THEME_DIVIDER,
            .width = {1, 1, 1, 1, 0},
        },
    }) {
        Clay_Color title_color = peer->e2ee_key_changed ? THEME_STATUS_ERROR
                                 : has_safety           ? THEME_STATUS_OK
                                                        : THEME_TEXT_DIM;
        const char *title = peer->e2ee_key_changed ? "KEY CHANGED"
                            : has_safety           ? "ENCRYPTED DM"
                                                   : "AWAITING KEY";
        CLAY_TEXT(clay_str(str_from_cstr(title)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = title_color,
            .wrapMode = CLAY_TEXT_WRAP_WORDS,
        }));
        if (has_safety) {
            CLAY_TEXT(clay_str(str_from_cstr("Compare this safety number with them in person:")),
                      CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
                .wrapMode = CLAY_TEXT_WRAP_WORDS,
            }));
            member_list_safety_rows(safety, frame);
            char fp[E2EE_FINGERPRINT_CHARS] = {0};
            e2ee_key_fingerprint(peer->e2ee_key.ed25519_pk, fp);
            StrSlice fp_line = ui_frame_format(frame, "Peer key: %.19s", fp);
            CLAY_TEXT(clay_str(fp_line), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
                .wrapMode = CLAY_TEXT_WRAP_WORDS,
            }));
        } else {
            CLAY_TEXT(clay_str(str_from_cstr("Peer has not published an E2EE identity key yet.")),
                      CLAY_TEXT_CONFIG({
                          .fontId = FONT_ID_SMALL,
                          .fontSize = FONT_SIZE_SMALL,
                          .textColor = THEME_TEXT_DIM,
                          .wrapMode = CLAY_TEXT_WRAP_WORDS,
                      }));
        }
    }
}

// One presence group ("ONLINE — 3"); skipped when it is empty.
static uint32_t member_list_section(const AppState *state, size_t first, size_t count, bool is_online,
                                    size_t total, uint32_t budget, Arena *frame) {
    if (total == 0 || budget == 0) {
        return 0;
    }
    StrSlice title = ui_frame_format(frame, "%s  \u2014  %zu", is_online ? "ONLINE" : "OFFLINE", total);
    side_panel_section_title(title, NULL);
    return member_list_pass(state, first, count, is_online, budget, frame);
}

// Laid out like the left sidebar: a header bar level with the channel
// header, then a scrolling list with the same padding, titles and rows.
void member_list_layout(const AppState *state, Arena *frame) {
    const DirChannel *active = app_active_channel(state);
    bool has_dm_card = active != NULL && active->dm_peer_id != 0;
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
        .border = {.color = THEME_DIVIDER, .width = {.left = 1}},
    }) {
        side_panel_header(str_from_cstr(has_dm_card ? TR("Details") : TR("Members")),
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
            if (has_dm_card) {
                member_list_dm_e2ee_info(state, active, frame);
            }
            uint32_t drawn = member_list_section(state, first, count, true, online, MEMBER_LIST_MAX_ROWS, frame);
            member_list_section(state, first, count, false, count - online, MEMBER_LIST_MAX_ROWS - drawn, frame);
        }
    }
}
