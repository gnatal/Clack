#include "ui/components/chat/key_change_notice.h"

#include "core/i18n.h"
#include "ui/components/widgets/icon.h"
#include "ui/render/clay_util.h"
#include "ui/render/view.h"
#include "ui/theme/theme.h"

#define KEY_NOTICE_MAX_NAMES 3u

static void key_notice_text(StrSlice text) {
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
        }));
    }
}

static Clay_ElementDeclaration key_notice_box(Clay_Color border) {
    return (Clay_ElementDeclaration){
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_S, THEME_PAD_S, 4, 4},
            .childGap = THEME_PAD_S,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = border, .width = CLAY_BORDER_OUTSIDE(1)},
    };
}

static void key_notice_dismiss(KeyNoticePlace place, Arena *frame) {
    if (place == KEY_NOTICE_IN_LIST) {
        return;
    }
    IconTool dismiss = {.icon = UI_ICON_CLOSE, .tooltip = str_from_cstr(TR("Dismiss")), .is_tip_above = true};
    icon_tool(CLAY_IDI(KEY_NOTICE_DISMISS_ID, (uint32_t)place), &dismiss, frame);
}

static StrSlice key_notice_names(const AppState *state, const DirChannel *channel, AppGroupKeyState key_state,
                                 Arena *frame) {
    const DirUser *users[KEY_NOTICE_MAX_NAMES] = {0};
    size_t total = app_group_list_members_by_key(state, channel, key_state, users, KEY_NOTICE_MAX_NAMES);
    if (total == 0) {
        return str_make("", 0);
    }
    size_t shown = (total < KEY_NOTICE_MAX_NAMES) ? total : KEY_NOTICE_MAX_NAMES;
    StrSlice names = str_from_cstr(dir_user_label(users[0]));
    for (size_t i = 1; i < shown; i++) {
        names = ui_frame_format(frame, "%.*s, %s", (int)names.len, names.ptr, dir_user_label(users[i]));
    }
    if (total > shown) {
        names = ui_frame_format(frame, TR("%.*s and %u more"), (int)names.len, names.ptr, (unsigned)(total - shown));
    }
    return names;
}

static void key_notice_trust_action(const AppState *state, const DirChannel *channel, KeyNoticePlace place,
                                    Arena *frame) {
    if (place == KEY_NOTICE_IN_LIST) {
        return;
    }
    const DirUser *single = NULL;
    size_t total = app_group_list_members_by_key(state, channel, APP_GROUP_KEY_CHANGED, &single, 1u);
    if (total != 1u || single == NULL || single < state->dir.users ||
        (size_t)(single - state->dir.users) >= state->dir.user_count) {
        return;
    }
    Clay_ElementId eid = CLAY_IDI(KEY_NOTICE_TRUST_KEY_ID, (uint32_t)(single - state->dir.users));
    CLAY({
        .id = eid,
        .layout = {.padding = {8, 8, 4, 4}, .childGap = 6,
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = Clay_PointerOver(eid) ? THEME_ROW_HOVER : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(UI_ICON_SHIELD, 14.0f, THEME_TEXT, frame);
        CLAY_TEXT(clay_str(str_from_cstr("Accept New Key")), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

static void key_notice_members(const AppState *state, const DirChannel *channel, KeyNoticePlace place,
                               Arena *frame) {
    StrSlice changed = key_notice_names(state, channel, APP_GROUP_KEY_CHANGED, frame);
    if (changed.len > 0) {
        CLAY(key_notice_box(THEME_STATUS_ERROR)) {
            key_notice_text(ui_frame_format(frame, TR("Cannot read what you send here: %.*s. Their encryption key "
                                                      "changed. If you expected that, choose Accept New Key at the "
                                                      "top of your conversation with them."),
                                            (int)changed.len, changed.ptr));
            key_notice_trust_action(state, channel, place, frame);
        }
    }
    StrSlice missing = key_notice_names(state, channel, APP_GROUP_KEY_MISSING, frame);
    if (missing.len > 0) {
        CLAY(key_notice_box(THEME_STATUS_WAIT)) {
            key_notice_text(ui_frame_format(frame, TR("Cannot read what you send here: %.*s. They have no encryption "
                                                      "key yet. Once they sign in, they can read what you send from "
                                                      "then on."),
                                            (int)missing.len, missing.ptr));
            key_notice_dismiss(place, frame);
        }
    }
}

void key_change_notice_layout(const AppState *state, const DirChannel *channel, KeyNoticePlace place,
                              Arena *frame) {
    if (channel == NULL || channel->is_archived) {
        return;
    }
    const char *reason = app_e2ee_send_block_reason(state, channel);
    if (reason != NULL) {
        CLAY(key_notice_box(THEME_STATUS_ERROR)) {
            key_notice_text(str_from_cstr(reason));
        }
        return;
    }
    key_notice_members(state, channel, place, frame);
}
