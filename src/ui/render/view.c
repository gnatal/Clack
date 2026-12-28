#include "ui/render/view.h"

#include <stdarg.h>
#include <stdio.h>

#include "core/i18n.h"
#include "ui/platform/a11y.h"
#include "ui/render/clay_util.h"
#include "ui/components/settings/account_views.h"
#include "ui/components/dialogs/admin_console.h"
#include "ui/components/navigation/activity_bar.h"
#include "ui/components/panels/call_bar.h"
#include "ui/components/navigation/channel_header.h"
#include "ui/components/dialogs/channel_views.h"
#include "ui/components/chat/chat_feed.h"
#include "ui/components/chat/emoji_picker.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/chat/key_change_notice.h"
#include "ui/components/dialogs/media_viewer.h"
#include "ui/components/panels/member_list.h"
#include "ui/components/dialogs/modals.h"
#include "ui/components/panels/pins_panel.h"
#include "ui/components/panels/profile_panel.h"
#include "ui/components/panels/productivity_views.h"
#include "ui/components/panels/unreads_view.h"
#include "ui/components/settings/settings_modal.h"
#include "ui/components/navigation/moderation_banner.h"
#include "ui/components/navigation/server_key_banner.h"
#include "ui/components/navigation/sidebar.h"
#include "ui/components/chat/thread_panel.h"
#include "ui/components/dialogs/welcome.h"
#include "ui/render/rich_view.h"
#include "ui/theme/theme.h"

StrSlice ui_frame_format(Arena *frame, const char *fmt, ...) {
    StrSlice empty = {0};
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(args);
        return empty;
    }
    char *buf = arena_alloc(frame, (size_t)needed + 1, 1);
    if (buf == NULL) {
        va_end(args);
        return empty;
    }
    vsnprintf(buf, (size_t)needed + 1, fmt, args);
    va_end(args);
    return str_make(buf, (size_t)needed);
}

const DirUser *ui_dm_peer(const AppState *state, const DirChannel *channel) {
    if (channel == NULL || channel->dm_peer_id == 0) {
        return NULL;
    }
    return dir_find_user(&state->dir, channel->dm_peer_id);
}

static StrSlice ui_group_dm_title(const AppState *state, const DirChannel *channel, Arena *frame) {
    char names[256] = {0};
    size_t used = 0;
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, channel->id, &first);
    for (size_t i = 0; i < count; i++) {
        const DirUser *user = dir_find_user(&state->dir, state->dir.members[first + i].user_id);
        if (user == NULL || user->id == state->self_user_id) {
            continue;
        }
        int n = snprintf(names + used, sizeof(names) - used, "%s%s", (used > 0) ? ", " : "", dir_user_label(user));
        if (n < 0 || (size_t)n >= sizeof(names) - used) {
            break;
        }
        used += (size_t)n;
    }
    return ui_frame_format(frame, "%s", (used > 0) ? names : "Group DM");
}

StrSlice ui_channel_title(const AppState *state, const DirChannel *channel, Arena *frame) {
    if (channel == NULL) {
        return str_from_cstr("");
    }
    if (channel->is_group_dm) {
        return ui_group_dm_title(state, channel, frame);
    }
    if (channel->dm_peer_id == 0) {
        return ui_frame_format(frame, "#%s", channel->name);
    }
    const DirUser *peer = ui_dm_peer(state, channel);
    if (peer == NULL) {
        return str_from_cstr("Unknown user");
    }
    if (peer->id == state->self_user_id) {
        return ui_frame_format(frame, "%s (you)", dir_user_label(peer));
    }
    return str_from_cstr(dir_user_label(peer));
}

static void ui_chat_pane(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("ChatPane"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
    }) {
        channel_header_layout(state, frame);
        channel_header_e2ee_banner_layout(state, frame);
        channel_bookmarks_bar_layout(state, frame);
        call_bar_layout(state, frame);
        ui_reminder_banner(state, frame);
        chat_feed_layout(state, frame);
        input_bar_layout(state, frame);
    }
}

static void ui_center_view(const AppState *state, Arena *frame) {
    if (state->notify.is_activity_open) {
        chat_feed_forget_layout();
        account_activity_view(state, frame);
    } else if (state->threads_view.is_active) {
        chat_feed_forget_layout();
        threads_view_layout(state, frame);
    } else if (state->prod.is_unreads_open) {
        chat_feed_forget_layout();
        unreads_view_layout(state, frame);
    } else if (state->prod.b != NULL && state->prod.b->is_later_view_open) {
        chat_feed_forget_layout();
        ui_later_view_layout(state, frame);
    } else if (state->prod.b != NULL && state->prod.b->is_scheduled_view_open) {
        chat_feed_forget_layout();
        ui_scheduled_view_layout(state, frame);
    } else {
        ui_chat_pane(state, frame);
    }
}

static void ui_center_pane(const AppState *state, Arena *frame) {
    CLAY({
        .id = CLAY_ID("CenterPane"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
    }) {
        server_key_banner_layout(state);
        moderation_banner_layout(state, frame);
        ui_center_view(state, frame);
    }
}

static bool ui_active_is_dm(const AppState *state) {
    const DirChannel *active = app_active_channel(state);
    return active != NULL && active->dm_peer_id != 0;
}

static void ui_side_pane(const AppState *state, Arena *frame) {
    if (state->notify.is_profile_open) {
        profile_panel_layout(state, frame);
    } else if (state->thread.is_open) {
        thread_panel_layout(state, frame);
    } else if (state->prod.is_pins_open && !app_alt_view_is_open(state)) {
        pins_panel_layout(state, frame);
    } else if (!ui_active_is_dm(state)) {
        member_list_layout(state, frame);
    }
}

static void ui_panes(const AppState *state, Arena *frame) {
    bool is_rtl = i18n_active_is_rtl();
    if (!is_rtl && state->rail.count > 0) {
        activity_bar_layout(state, frame);
    }
    if (state->modal == MODAL_SIGN_IN) {
        chat_feed_forget_layout();
        welcome_layout(state, frame);
    } else if (is_rtl) {
        ui_side_pane(state, frame);
        ui_center_pane(state, frame);
        sidebar_layout(state, frame);
    } else {
        sidebar_layout(state, frame);
        ui_center_pane(state, frame);
        ui_side_pane(state, frame);
    }
    if (is_rtl && state->rail.count > 0) {
        activity_bar_layout(state, frame);
    }
}

Clay_RenderCommandArray ui_build_layout(const AppState *state, UiText *text, Arena *frame) {
    rich_view_begin_frame(text);
    Clay_BeginLayout();
    CLAY({
        .id = CLAY_ID("Root"),
        .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}},
        .backgroundColor = THEME_BG,
    }) {
        ui_panes(state, frame);
        if (state->modal != MODAL_SIGN_IN) {
            emoji_picker_layout(state, frame);
            modals_layout(state, frame);
            media_viewer_layout(state, frame);
        }
    }
    return Clay_EndLayout();
}

static bool ui_id_is(Clay_ElementId id, const char *label) {
    return id.baseId == Clay_GetElementId(clay_str(str_from_cstr(label))).baseId;
}

static UiHit ui_hit_classify_emoji(Clay_ElementId id) {
    UiHit hit = {.index = id.offset};
    if (ui_id_is(id, INPUT_BAR_EMOJI_ID)) {
        hit.kind = UI_HIT_EMOJI_BUTTON;
    } else if (ui_id_is(id, EMOJI_PICKER_ITEM_ID)) {
        hit.kind = UI_HIT_PICKER_ITEM;
    } else if (ui_id_is(id, EMOJI_PICKER_TAB_ID)) {
        hit.kind = UI_HIT_PICKER_TAB;
    } else if (ui_id_is(id, EMOJI_PICKER_ADD_ID)) {
        hit.kind = UI_HIT_PICKER_ADD_EMOTE;
    } else if (ui_id_is(id, EMOJI_PICKER_ID)) {
        hit.kind = UI_HIT_PICKER_PANEL;
    } else if (ui_id_is(id, CHAT_FEED_REACTION_ID)) {
        hit.kind = UI_HIT_REACTION;
    } else if (ui_id_is(id, CHAT_FEED_ADD_REACTION_ID)) {
        hit.kind = UI_HIT_ADD_REACTION;
    } else if (ui_id_is(id, INPUT_BAR_SUGGESTION_ID)) {
        hit.kind = UI_HIT_AUTOCOMPLETE;
    } else {
        hit.index = 0;
    }
    return hit;
}

static UiHit ui_hit_classify_viewer(Clay_ElementId id) {
    UiHit hit = {0};
    if (ui_id_is(id, VIEWER_BACKDROP_ID)) {
        hit.kind = UI_HIT_VIEWER_BACKDROP;
    } else if (ui_id_is(id, VIEWER_CHROME_ID) || ui_id_is(id, VIEWER_CONTROLS_ID)) {
        hit.kind = UI_HIT_VIEWER_PANEL;
    } else if (ui_id_is(id, VIEWER_PICTURE_ID)) {
        hit.kind = UI_HIT_VIEWER_PICTURE;
    } else if (ui_id_is(id, VIEWER_PLAY_ID)) {
        hit.kind = UI_HIT_VIEWER_PLAY;
    } else if (ui_id_is(id, VIEWER_SCRUB_ID)) {
        hit.kind = UI_HIT_VIEWER_SCRUB;
    } else if (ui_id_is(id, VIEWER_CLOSE_ID)) {
        hit.kind = UI_HIT_VIEWER_CLOSE;
    } else if (ui_id_is(id, VIEWER_FULLSCREEN_ID)) {
        hit.kind = UI_HIT_VIEWER_FULLSCREEN;
    } else if (ui_id_is(id, VIEWER_SAVE_ID)) {
        hit.kind = UI_HIT_VIEWER_SAVE;
    } else if (ui_id_is(id, CHAT_FEED_MEDIA_EXPAND_ID)) {
        hit.kind = UI_HIT_MEDIA_EXPAND;
        hit.index = id.offset;
    }
    return hit;
}

static UiHit ui_hit_classify_profile(Clay_ElementId id) {
    UiHit hit = {0};
    if (ui_id_is(id, INPUT_BAR_FIELD_ID) && id.offset >= (uint32_t)INPUT_FIELD_MODAL) {
        hit.kind = UI_HIT_MODAL_FIELD;
        hit.index = id.offset - (uint32_t)INPUT_FIELD_MODAL;
    } else if (ui_id_is(id, INPUT_BAR_FIELD_ID) && id.offset == (uint32_t)INPUT_FIELD_THREAD) {
        hit.kind = UI_HIT_THREAD_FIELD;
    } else if (ui_id_is(id, INPUT_BAR_FIELD_ID) && id.offset == (uint32_t)INPUT_FIELD_COMPOSER) {
        hit.kind = UI_HIT_COMPOSER_FIELD;
    } else if (ui_id_is(id, SETTINGS_LINK_UNFURL_ID)) {
        hit.kind = UI_HIT_LINK_UNFURL_TOGGLE;
    } else if (ui_id_is(id, INPUT_BAR_FORMAT_TOGGLE_ID)) {
        hit.kind = UI_HIT_FORMAT_TOGGLE;
    } else if (ui_id_is(id, INPUT_BAR_FORMAT_BTN_ID)) {
        hit.kind = UI_HIT_FORMAT_APPLY;
        hit.index = id.offset;
    } else if (ui_id_is(id, INPUT_BAR_EDIT_CANCEL_ID)) {
        hit.kind = UI_HIT_EDIT_CANCEL;
    } else if (ui_id_is(id, INPUT_BAR_SEND_ID)) {
        hit.kind = UI_HIT_INPUT_SEND;
    } else if (ui_id_is(id, INPUT_BAR_MENTION_ID)) {
        hit.kind = UI_HIT_MENTION_INSERT;
    } else if (ui_id_is(id, INPUT_BAR_VIDEO_ID)) {
        hit.kind = UI_HIT_INPUT_VIDEO;
    } else if (ui_id_is(id, INPUT_BAR_MIC_ID)) {
        hit.kind = UI_HIT_INPUT_MIC;
    } else if (ui_id_is(id, INPUT_BAR_CODE_ID)) {
        hit.kind = UI_HIT_INPUT_CODE;
    } else if (ui_id_is(id, INPUT_BAR_STAGE_REMOVE_ID)) {
        hit.kind = UI_HIT_STAGE_REMOVE;
        hit.index = id.offset;
    } else if (ui_id_is(id, INPUT_BAR_STAGE_ERROR_DISMISS_ID)) {
        hit.kind = UI_HIT_STAGE_ERROR_DISMISS;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHAT_FEED_REPLY_ID) || ui_id_is(id, CHAT_FEED_THREAD_BAR_ID)) {
        hit.kind = UI_HIT_MSG_REPLY;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHAT_FEED_EDIT_ID)) {
        hit.kind = UI_HIT_MSG_EDIT;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHAT_FEED_DELETE_ID)) {
        hit.kind = UI_HIT_MSG_DELETE;
        hit.index = id.offset;
    } else if (ui_id_is(id, THREAD_PANEL_CLOSE_ID)) {
        hit.kind = UI_HIT_THREAD_CLOSE;
    } else if (ui_id_is(id, THREAD_PANEL_BROADCAST_ID)) {
        hit.kind = UI_HIT_THREAD_BROADCAST_TOGGLE;
    } else if (ui_id_is(id, THREAD_PANEL_ATTACH_ID)) {
        hit.kind = UI_HIT_THREAD_ATTACH;
    } else if (ui_id_is(id, THREAD_PANEL_EMOJI_ID)) {
        hit.kind = UI_HIT_THREAD_EMOJI_BUTTON;
    } else if (ui_id_is(id, THREAD_PANEL_FORMAT_TOGGLE_ID)) {
        hit.kind = UI_HIT_THREAD_FORMAT_TOGGLE;
    } else if (ui_id_is(id, THREAD_PANEL_FORMAT_BTN_ID)) {
        hit.kind = UI_HIT_THREAD_FORMAT_APPLY;
        hit.index = id.offset;
    } else if (ui_id_is(id, THREAD_PANEL_SEND_ID)) {
        hit.kind = UI_HIT_THREAD_SEND;
    } else if (ui_id_is(id, THREAD_PANEL_MENTION_ID)) {
        hit.kind = UI_HIT_THREAD_MENTION_INSERT;
    } else if (ui_id_is(id, THREAD_PANEL_STAGE_REMOVE_ID)) {
        hit.kind = UI_HIT_THREAD_STAGE_REMOVE;
        hit.index = id.offset;
    } else if (ui_id_is(id, THREAD_PANEL_MEDIA_PLAY_ID) || ui_id_is(id, THREAD_PANEL_MEDIA_BOX_ID)) {
        hit.kind = UI_HIT_THREAD_MEDIA_PLAY;
        hit.index = id.offset;
    } else if (ui_id_is(id, THREAD_PANEL_MEDIA_SCRUB_ID)) {
        hit.kind = UI_HIT_THREAD_MEDIA_SCRUB;
        hit.index = id.offset;
    } else if (ui_id_is(id, THREAD_PANEL_MEDIA_SAVE_ID)) {
        hit.kind = UI_HIT_THREAD_MEDIA_SAVE;
        hit.index = id.offset;
    } else if (ui_id_is(id, THREAD_PANEL_MEDIA_EXPAND_ID)) {
        hit.kind = UI_HIT_THREAD_MEDIA_EXPAND;
        hit.index = id.offset;
    } else if (ui_id_is(id, THREAD_PANEL_REACTION_ID)) {
        hit.kind = UI_HIT_THREAD_REACTION;
        hit.index = id.offset;
    } else if (ui_id_is(id, THREAD_PANEL_ADD_REACT_ID)) {
        hit.kind = UI_HIT_THREAD_ADD_REACTION;
        hit.index = id.offset;
    } else if (ui_id_is(id, SIDEBAR_THREADS_ID)) {
        hit.kind = UI_HIT_THREADS_VIEW;
    } else if (ui_id_is(id, THREADS_VIEW_ITEM_ID)) {
        hit.kind = UI_HIT_THREADS_ITEM;
        hit.index = id.offset;
    } else if (ui_id_is(id, MODAL_SIGN_OUT_ID)) {
        hit.kind = UI_HIT_SIGN_OUT;
    } else if (ui_id_is(id, MODAL_AVATAR_PICK_ID)) {
        hit.kind = UI_HIT_AVATAR_PICK;
    } else if (ui_id_is(id, MODAL_AVATAR_REMOVE_ID)) {
        hit.kind = UI_HIT_AVATAR_REMOVE;
    } else if (ui_id_is(id, MODAL_AVATAR_CROP_ID)) {
        hit.kind = UI_HIT_AVATAR_CROP;
    } else if (ui_id_is(id, MODAL_AVATAR_ZOOM_ID)) {
        hit.kind = UI_HIT_AVATAR_ZOOM;
    } else if (ui_id_is(id, MODAL_AVATAR_ZOOM_STEP_ID)) {
        hit.kind = UI_HIT_AVATAR_ZOOM_STEP;
        hit.index = id.offset;
    } else if (ui_id_is(id, SIDEBAR_PROFILE_ID)) {
        hit.kind = UI_HIT_PROFILE_OPEN;
    } else if (ui_id_is(id, SIDEBAR_SETTINGS_ID)) {
        hit.kind = UI_HIT_SETTINGS_OPEN;
    } else if (ui_id_is(id, SETTINGS_TAB_ID)) {
        hit.kind = UI_HIT_SETTINGS_TAB;
        hit.index = id.offset;
    } else if (ui_id_is(id, SETTINGS_THEME_PRESET_ID)) {
        hit.kind = UI_HIT_THEME_SELECT_PRESET;
        hit.index = id.offset;
    } else if (ui_id_is(id, SETTINGS_THEME_CUSTOM_ID)) {
        hit.kind = UI_HIT_THEME_SELECT_CUSTOM;
        hit.index = id.offset;
    } else if (ui_id_is(id, SETTINGS_THEME_IMPORT_ID)) {
        hit.kind = UI_HIT_THEME_IMPORT;
    } else if (ui_id_is(id, SETTINGS_ZOOM_OUT_ID)) {
        hit.kind = UI_HIT_ZOOM_OUT;
    } else if (ui_id_is(id, SETTINGS_ZOOM_IN_ID)) {
        hit.kind = UI_HIT_ZOOM_IN;
    } else if (ui_id_is(id, SETTINGS_ZOOM_RESET_ID)) {
        hit.kind = UI_HIT_ZOOM_RESET;
    } else if (ui_id_is(id, SETTINGS_DENSITY_ID)) {
        hit.kind = UI_HIT_DENSITY_SET;
        hit.index = id.offset;
    } else if (ui_id_is(id, SETTINGS_REDUCED_MOTION_ID)) {
        hit.kind = UI_HIT_REDUCED_MOTION_TOGGLE;
    } else if (ui_id_is(id, MODAL_CLOSE_ID)) {
        hit.kind = UI_HIT_MODAL_CLOSE;
    } else if (ui_id_is(id, WELCOME_MODE_ID)) {
        hit.kind = UI_HIT_AUTH_MODE;
        hit.index = id.offset;
    } else if (ui_id_is(id, SETTINGS_READ_RECEIPTS_ID)) {
        hit.kind = UI_HIT_READ_RECEIPTS_TOGGLE;
    } else if (ui_id_is(id, MEMBER_LIST_ROW_ID)) {
        hit.kind = UI_HIT_MEMBER;
        hit.index = id.offset;
    } else if (ui_id_is(id, SIDEBAR_NEW_DM_ID)) {
        hit.kind = UI_HIT_NEW_DM;
    } else {
        hit = ui_hit_classify_emoji(id);
    }
    if (hit.kind == UI_HIT_NONE) {
        hit = ui_hit_classify_viewer(id);
    }
    return hit;
}

static UiHit ui_hit_classify_group(Clay_ElementId id) {
    UiHit hit = {0};
    if (ui_id_is(id, CHANNEL_HEADER_SEARCH_ID)) {
        hit.kind = UI_HIT_SEARCH_OPEN;
    } else if (ui_id_is(id, MODAL_SEARCH_HIT_ID)) {
        hit.kind = UI_HIT_SEARCH_RESULT;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHANNEL_HEADER_MEMBERS_ID)) {
        hit.kind = UI_HIT_MEMBERS_OPEN;
    } else if (ui_id_is(id, MODAL_MEMBER_REMOVE_ID)) {
        hit.kind = UI_HIT_MEMBER_REMOVE;
        hit.index = id.offset;
    } else if (ui_id_is(id, MODAL_LEAVE_ID)) {
        hit.kind = UI_HIT_LEAVE_CHANNEL;
    }
    return hit;
}

static UiHit ui_hit_classify_productivity(Clay_ElementId id) {
    UiHit hit = {0};
    if (ui_id_is(id, CHAT_FEED_PIN_ID)) {
        hit.kind = UI_HIT_MSG_PIN;
    } else if (ui_id_is(id, CHAT_FEED_MARK_UNREAD_ID)) {
        hit.kind = UI_HIT_MSG_MARK_UNREAD;
    } else if (ui_id_is(id, CHAT_FEED_COPY_LINK_ID)) {
        hit.kind = UI_HIT_MSG_COPY_LINK;
    } else if (ui_id_is(id, CHAT_FEED_JUMP_UNREAD_ID)) {
        hit.kind = UI_HIT_JUMP_UNREAD;
    } else if (ui_id_is(id, CHANNEL_HEADER_PINS_ID)) {
        hit.kind = UI_HIT_PINS_OPEN;
    } else if (ui_id_is(id, PINS_PANEL_CLOSE_ID)) {
        hit.kind = UI_HIT_PINS_CLOSE;
    } else if (ui_id_is(id, PINS_PANEL_JUMP_ID)) {
        hit.kind = UI_HIT_PIN_JUMP;
    } else if (ui_id_is(id, PINS_PANEL_UNPIN_ID)) {
        hit.kind = UI_HIT_PIN_UNPIN;
    } else if (ui_id_is(id, SIDEBAR_UNREADS_ID)) {
        hit.kind = UI_HIT_UNREADS_VIEW;
    } else if (ui_id_is(id, SIDEBAR_LATER_ID)) {
        hit.kind = UI_HIT_LATER_VIEW;
    } else if (ui_id_is(id, SIDEBAR_SCHEDULED_ID)) {
        hit.kind = UI_HIT_SCHEDULED_VIEW;
    } else if (ui_id_is(id, PROD_LATER_TAB_ID)) {
        hit.kind = UI_HIT_LATER_TAB;
    } else if (ui_id_is(id, PROD_BOOKMARK_JUMP_ID)) {
        hit.kind = UI_HIT_BOOKMARK_JUMP;
    } else if (ui_id_is(id, PROD_BOOKMARK_STATUS_ID)) {
        hit.kind = UI_HIT_BOOKMARK_STATUS;
    } else if (ui_id_is(id, PROD_BOOKMARK_REMOVE_ID)) {
        hit.kind = UI_HIT_BOOKMARK_REMOVE;
    } else if (ui_id_is(id, PROD_REMINDER_SNOOZE_ID)) {
        hit.kind = UI_HIT_REMINDER_SNOOZE;
    } else if (ui_id_is(id, PROD_REMINDER_COMPLETE_ID)) {
        hit.kind = UI_HIT_REMINDER_COMPLETE;
    } else if (ui_id_is(id, PROD_REMINDER_RESTORE_ID)) {
        hit.kind = UI_HIT_REMINDER_RESTORE;
    } else if (ui_id_is(id, PROD_REMINDER_REMOVE_ID)) {
        hit.kind = UI_HIT_REMINDER_REMOVE;
    } else if (ui_id_is(id, PROD_REMINDER_JUMP_ID)) {
        hit.kind = UI_HIT_REMINDER_JUMP;
    } else if (ui_id_is(id, PROD_SCHEDULED_EDIT_ID)) {
        hit.kind = UI_HIT_SCHEDULED_EDIT;
    } else if (ui_id_is(id, PROD_SCHEDULED_SEND_NOW_ID)) {
        hit.kind = UI_HIT_SCHEDULED_SEND_NOW;
    } else if (ui_id_is(id, PROD_SCHEDULED_CANCEL_ID)) {
        hit.kind = UI_HIT_SCHEDULED_CANCEL;
    } else if (ui_id_is(id, CHAT_FEED_SAVE_LATER_ID)) {
        hit.kind = UI_HIT_MSG_SAVE_LATER;
    } else if (ui_id_is(id, CHAT_FEED_REMIND_ID)) {
        hit.kind = UI_HIT_MSG_REMIND;
    } else if (ui_id_is(id, CHAT_FEED_FORWARD_ID)) {
        hit.kind = UI_HIT_MSG_FORWARD;
    } else if (ui_id_is(id, CHAT_FEED_QUOTE_ID)) {
        hit.kind = UI_HIT_MSG_QUOTE;
    } else if (ui_id_is(id, CHAT_FEED_TRANSLATE_ID)) {
        hit.kind = UI_HIT_MSG_TRANSLATE;
    } else if (ui_id_is(id, CHAT_FEED_MORE_ID)) {
        hit.kind = UI_HIT_MSG_MORE;
    } else if (ui_id_is(id, CHAT_FEED_REPORT_ID)) {
        hit.kind = UI_HIT_MSG_REPORT;
    } else if (ui_id_is(id, INPUT_BAR_SEND_LATER_ID)) {
        hit.kind = UI_HIT_SEND_LATER_MENU;
    } else if (ui_id_is(id, INPUT_BAR_SEND_LATER_PRESET_ID)) {
        hit.kind = UI_HIT_SEND_LATER_PRESET;
    } else if (ui_id_is(id, INPUT_BAR_SNIPPET_ID)) {
        hit.kind = UI_HIT_SNIPPET_OPEN;
    } else if (ui_id_is(id, CHAT_FEED_SNIPPET_TOGGLE_ID)) {
        hit.kind = UI_HIT_SNIPPET_TOGGLE;
    } else if (ui_id_is(id, CHAT_FEED_SNIPPET_COPY_ID)) {
        hit.kind = UI_HIT_SNIPPET_COPY;
    } else if (ui_id_is(id, CHAT_FEED_SNIPPET_SAVE_ID)) {
        hit.kind = UI_HIT_SNIPPET_SAVE;
    } else if (ui_id_is(id, CHAT_FEED_TRANSLATE_DISMISS_ID)) {
        hit.kind = UI_HIT_TRANSLATE_DISMISS;
    } else if (ui_id_is(id, MODAL_REMIND_PRESET_ID)) {
        hit.kind = UI_HIT_REMIND_PRESET;
    } else if (ui_id_is(id, MODAL_FORWARD_TARGET_ID)) {
        hit.kind = UI_HIT_FORWARD_TARGET;
    } else if (ui_id_is(id, KEY_NOTICE_DISMISS_ID)) {
        hit.kind = UI_HIT_KEY_NOTICE_DISMISS;
    } else if (ui_id_is(id, MODAL_SNIPPET_LANG_PREV_ID)) {
        hit.kind = UI_HIT_SNIPPET_LANG_PREV;
    } else if (ui_id_is(id, MODAL_SNIPPET_LANG_NEXT_ID)) {
        hit.kind = UI_HIT_SNIPPET_LANG_NEXT;
    } else if (ui_id_is(id, SETTINGS_TRANSLATE_TOGGLE_ID)) {
        hit.kind = UI_HIT_TRANSLATE_TOGGLE;
    } else if (ui_id_is(id, SETTINGS_TRANSLATE_CONFIG_ID)) {
        hit.kind = UI_HIT_TRANSLATE_CONFIGURE;
    }
    hit.index = id.offset;
    return hit;
}

static UiHit ui_hit_classify_call(Clay_ElementId id) {
    UiHit hit = {0};
    if (ui_id_is(id, CHANNEL_HEADER_HUDDLE_ID)) {
        hit.kind = UI_HIT_HUDDLE_TOGGLE;
    } else if (ui_id_is(id, HUDDLE_BAR_MUTE_ID)) {
        hit.kind = UI_HIT_HUDDLE_MUTE;
    } else if (ui_id_is(id, HUDDLE_BAR_VIDEO_ID)) {
        hit.kind = UI_HIT_HUDDLE_VIDEO;
    } else if (ui_id_is(id, HUDDLE_BAR_SCREEN_ID)) {
        hit.kind = UI_HIT_HUDDLE_SCREEN;
    } else if (ui_id_is(id, HUDDLE_BAR_RECORD_ID)) {
        hit.kind = UI_HIT_HUDDLE_RECORD;
    } else if (ui_id_is(id, HUDDLE_BAR_BLUR_ID) || ui_id_is(id, SETTINGS_CALL_BLUR_ID)) {
        hit.kind = UI_HIT_HUDDLE_BLUR;
    } else if (ui_id_is(id, HUDDLE_BAR_CAPTIONS_ID) || ui_id_is(id, SETTINGS_CALL_CAPTIONS_ID)) {
        hit.kind = UI_HIT_HUDDLE_CAPTIONS;
    } else if (ui_id_is(id, HUDDLE_BAR_THREAD_ID)) {
        hit.kind = UI_HIT_HUDDLE_THREAD;
    } else if (ui_id_is(id, HUDDLE_BAR_LEAVE_ID)) {
        hit.kind = UI_HIT_HUDDLE_LEAVE;
    } else if (ui_id_is(id, HUDDLE_BAR_CLEAR_ANN_ID)) {
        hit.kind = UI_HIT_HUDDLE_CLEAR_ANNOTATE;
    } else if (ui_id_is(id, CHANNEL_HEADER_CALL_ID)) {
        hit.kind = UI_HIT_CALL_VOICE;
    } else if (ui_id_is(id, CHANNEL_HEADER_VIDEO_ID)) {
        hit.kind = UI_HIT_CALL_VIDEO;
    } else if (ui_id_is(id, CHANNEL_HEADER_DEVICES_ID) || ui_id_is(id, CALL_BAR_DEVICES_ID)) {
        hit.kind = UI_HIT_CALL_DEVICES;
    } else if (ui_id_is(id, CALL_BAR_ACCEPT_ID)) {
        hit.kind = UI_HIT_CALL_ACCEPT;
    } else if (ui_id_is(id, CALL_BAR_ACCEPT_VIDEO_ID)) {
        hit.kind = UI_HIT_CALL_ACCEPT_VIDEO;
    } else if (ui_id_is(id, CALL_BAR_DECLINE_ID)) {
        hit.kind = UI_HIT_CALL_DECLINE;
    } else if (ui_id_is(id, CALL_BAR_MUTE_ID)) {
        hit.kind = UI_HIT_CALL_MUTE;
    } else if (ui_id_is(id, CALL_BAR_CAM_ID)) {
        hit.kind = UI_HIT_CALL_CAMERA;
    } else if (ui_id_is(id, CALL_BAR_SCREEN_ID)) {
        hit.kind = UI_HIT_CALL_SCREEN;
    } else if (ui_id_is(id, CALL_BAR_BLUR_ID)) {
        hit.kind = UI_HIT_CALL_BLUR;
    } else if (ui_id_is(id, CALL_BAR_HANGUP_ID)) {
        hit.kind = UI_HIT_CALL_HANGUP;
    } else if (ui_id_is(id, CALL_BAR_RELAY_ID) || ui_id_is(id, MODAL_CALL_RELAY_ID)) {
        hit.kind = UI_HIT_CALL_RELAY;
    } else if (ui_id_is(id, MODAL_CALL_MIC_ID)) {
        hit.kind = UI_HIT_CALL_PICK_MIC;
        hit.index = id.offset;
    } else if (ui_id_is(id, MODAL_CALL_SPEAKER_ID)) {
        hit.kind = UI_HIT_CALL_PICK_SPEAKER;
        hit.index = id.offset;
    } else if (ui_id_is(id, MODAL_CALL_CAMERA_ID)) {
        hit.kind = UI_HIT_CALL_PICK_CAMERA;
        hit.index = id.offset;
    } else {
        hit = ui_hit_classify_group(id);
    }
    if (hit.kind == UI_HIT_NONE) {
        hit = ui_hit_classify_productivity(id);
    }
    return hit;
}

static UiHit ui_hit_classify(Clay_ElementId id) {
    UiHit hit = {0};
    if (ui_id_is(id, SIDEBAR_ROW_ID) || ui_id_is(id, UNREADS_VIEW_ITEM_ID)) {
        hit.kind = UI_HIT_CHANNEL;
        hit.index = id.offset;
    } else if (ui_id_is(id, ACTIVITY_BAR_TILE_ID)) {
        hit.kind = UI_HIT_WORKSPACE_TILE;
        hit.index = id.offset;
    } else if (ui_id_is(id, ACTIVITY_BAR_ADD_ID)) {
        hit.kind = UI_HIT_WORKSPACE_ADD;
    } else if (ui_id_is(id, ACTIVITY_BAR_USER_ID)) {
        hit.kind = UI_HIT_USER_MENU_TOGGLE;
    } else if (ui_id_is(id, SETTINGS_INVITE_LINK_ID)) {
        hit.kind = UI_HIT_WORKSPACE_INVITE_CREATE;
    } else if (ui_id_is(id, SIDEBAR_NEW_CHANNEL_ID)) {
        hit.kind = UI_HIT_NEW_CHANNEL;
    } else if (ui_id_is(id, CHANNEL_HEADER_INVITE_ID)) {
        hit.kind = UI_HIT_INVITE;
    } else if (ui_id_is(id, CHANNEL_HEADER_TRUST_KEY_ID)) {
        hit.kind = UI_HIT_E2EE_TRUST_KEY;
    } else if (ui_id_is(id, KEY_NOTICE_TRUST_KEY_ID)) {
        hit.kind = UI_HIT_E2EE_TRUST_KEY;
        hit.index = id.offset + 1u;
    } else if (ui_id_is(id, MODAL_SUBMIT_ID)) {
        hit.kind = UI_HIT_MODAL_SUBMIT;
    } else if (ui_id_is(id, MODAL_CANCEL_ID)) {
        hit.kind = UI_HIT_MODAL_CANCEL;
    } else if (ui_id_is(id, MODAL_PANEL_ID)) {
        hit.kind = UI_HIT_MODAL_PANEL;
    } else if (ui_id_is(id, MODAL_BACKDROP_ID)) {
        hit.kind = UI_HIT_MODAL_BACKDROP;
    } else if (ui_id_is(id, INPUT_BAR_ATTACH_ID)) {
        hit.kind = UI_HIT_ATTACH;
    } else if (ui_id_is(id, CHAT_FEED_MEDIA_PLAY_ID) || ui_id_is(id, CHAT_FEED_MEDIA_BOX_ID)) {
        hit.kind = UI_HIT_MEDIA_PLAY;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHAT_FEED_MEDIA_SCRUB_ID)) {
        hit.kind = UI_HIT_MEDIA_SCRUB;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHAT_FEED_MEDIA_SAVE_ID)) {
        hit.kind = UI_HIT_MEDIA_SAVE;
        hit.index = id.offset;
    } else if (ui_id_is(id, ACCOUNT_ACTION_ID)) {
        hit.kind = UI_HIT_ACCOUNT_ACTION;
        hit.index = id.offset;
    } else if (ui_id_is(id, CHANNEL_ACTION_ID)) {
        hit.kind = UI_HIT_CHANNEL_ACTION;
        hit.index = id.offset;
    } else if (ui_id_is(id, APPS_ACTION_ID)) {
        hit.kind = UI_HIT_APPS_ACTION;
        hit.index = id.offset;
    } else if (ui_id_is(id, POLISH_ACTION_ID)) {
        hit.kind = UI_HIT_POLISH_ACTION;
        hit.index = id.offset;
    } else if (ui_id_is(id, ADMIN_ACTION_ID)) {
        hit.kind = UI_HIT_ADMIN_ACTION;
        hit.index = id.offset;
    } else if (ui_id_is(id, ACCOUNT_USER_ID)) {
        hit.kind = UI_HIT_USER_CARD;
        hit.index = id.offset;
    } else {
        hit = ui_hit_classify_profile(id);
        if (hit.kind == UI_HIT_NONE) {
            hit = ui_hit_classify_call(id);
        }
    }
    return hit;
}

static float ui_hit_fraction(Clay_ElementId id, float x) {
    Clay_ElementData data = Clay_GetElementData(id);
    if (!data.found || data.boundingBox.width <= 0.0f) {
        return 0.0f;
    }
    float f = (x - data.boundingBox.x) / data.boundingBox.width;
    return (f < 0.0f) ? 0.0f : ((f > 1.0f) ? 1.0f : f);
}

static int ui_hit_priority(UiHitKind kind) {
    switch (kind) {
    case UI_HIT_VIEWER_PLAY:
    case UI_HIT_VIEWER_SCRUB:
    case UI_HIT_VIEWER_CLOSE:
    case UI_HIT_VIEWER_FULLSCREEN:
    case UI_HIT_VIEWER_SAVE:     return 7;
    case UI_HIT_VIEWER_PICTURE:
    case UI_HIT_VIEWER_PANEL:    return 6;
    case UI_HIT_VIEWER_BACKDROP: return 5;
    case UI_HIT_MEDIA_EXPAND:
    case UI_HIT_THREAD_MEDIA_EXPAND:
    case UI_HIT_SEND_LATER_PRESET: return 4;
    case UI_HIT_MODAL_SUBMIT:
    case UI_HIT_MODAL_CANCEL:
    case UI_HIT_ATTACH:
    case UI_HIT_MEDIA_PLAY:
    case UI_HIT_MEDIA_SCRUB:
    case UI_HIT_MEDIA_SAVE:
    case UI_HIT_CHANNEL:
    case UI_HIT_NEW_CHANNEL:
    case UI_HIT_INVITE:
    case UI_HIT_EMOJI_BUTTON:
    case UI_HIT_PICKER_TAB:
    case UI_HIT_PICKER_ITEM:
    case UI_HIT_PICKER_ADD_EMOTE:
    case UI_HIT_REACTION:
    case UI_HIT_ADD_REACTION:
    case UI_HIT_AUTOCOMPLETE:
    case UI_HIT_MODAL_FIELD:
    case UI_HIT_PROFILE_OPEN:
    case UI_HIT_AVATAR_PICK:
    case UI_HIT_AVATAR_REMOVE:
    case UI_HIT_AVATAR_CROP:
    case UI_HIT_AVATAR_ZOOM:
    case UI_HIT_AVATAR_ZOOM_STEP:
    case UI_HIT_SIGN_OUT:
    case UI_HIT_MODAL_CLOSE:
    case UI_HIT_AUTH_MODE:
    case UI_HIT_MEMBER:
    case UI_HIT_NEW_DM:
    case UI_HIT_CALL_VOICE:
    case UI_HIT_CALL_VIDEO:
    case UI_HIT_CALL_ACCEPT:
    case UI_HIT_CALL_ACCEPT_VIDEO:
    case UI_HIT_CALL_DECLINE:
    case UI_HIT_CALL_MUTE:
    case UI_HIT_CALL_CAMERA:
    case UI_HIT_CALL_SCREEN:
    case UI_HIT_CALL_BLUR:
    case UI_HIT_CALL_HANGUP:
    case UI_HIT_CALL_DEVICES:
    case UI_HIT_CALL_RELAY:
    case UI_HIT_CALL_PICK_MIC:
    case UI_HIT_CALL_PICK_SPEAKER:
    case UI_HIT_CALL_PICK_CAMERA:
    case UI_HIT_HUDDLE_TOGGLE:
    case UI_HIT_HUDDLE_MUTE:
    case UI_HIT_HUDDLE_VIDEO:
    case UI_HIT_HUDDLE_SCREEN:
    case UI_HIT_HUDDLE_RECORD:
    case UI_HIT_HUDDLE_BLUR:
    case UI_HIT_HUDDLE_CAPTIONS:
    case UI_HIT_HUDDLE_THREAD:
    case UI_HIT_HUDDLE_LEAVE:
    case UI_HIT_HUDDLE_CLEAR_ANNOTATE:
    case UI_HIT_E2EE_TRUST_KEY:
    case UI_HIT_SEARCH_OPEN:
    case UI_HIT_SEARCH_RESULT:
    case UI_HIT_MEMBERS_OPEN:
    case UI_HIT_MEMBER_REMOVE:
    case UI_HIT_LEAVE_CHANNEL:
    case UI_HIT_SETTINGS_OPEN:
    case UI_HIT_SETTINGS_TAB:
    case UI_HIT_THEME_SELECT_PRESET:
    case UI_HIT_THEME_SELECT_CUSTOM:
    case UI_HIT_THEME_IMPORT:
    case UI_HIT_ZOOM_OUT:
    case UI_HIT_ZOOM_IN:
    case UI_HIT_ZOOM_RESET:
    case UI_HIT_DENSITY_SET:
    case UI_HIT_REDUCED_MOTION_TOGGLE:
    case UI_HIT_LINK_UNFURL_TOGGLE:
    case UI_HIT_FORMAT_TOGGLE:
    case UI_HIT_FORMAT_APPLY:
    case UI_HIT_EDIT_CANCEL:
    case UI_HIT_COMPOSER_FIELD:
    case UI_HIT_THREAD_FIELD:
    case UI_HIT_MSG_REPLY:
    case UI_HIT_MSG_EDIT:
    case UI_HIT_MSG_DELETE:
    case UI_HIT_THREAD_CLOSE:
    case UI_HIT_THREAD_BROADCAST_TOGGLE:
    case UI_HIT_THREAD_EMOJI_BUTTON:
    case UI_HIT_THREAD_REACTION:
    case UI_HIT_THREAD_ADD_REACTION:
    case UI_HIT_THREADS_VIEW:
    case UI_HIT_THREADS_ITEM:
    case UI_HIT_INPUT_SEND:
    case UI_HIT_MENTION_INSERT:
    case UI_HIT_INPUT_VIDEO:
    case UI_HIT_INPUT_MIC:
    case UI_HIT_INPUT_CODE:
    case UI_HIT_STAGE_REMOVE:
    case UI_HIT_THREAD_ATTACH:
    case UI_HIT_THREAD_FORMAT_TOGGLE:
    case UI_HIT_THREAD_FORMAT_APPLY:
    case UI_HIT_THREAD_SEND:
    case UI_HIT_THREAD_MENTION_INSERT:
    case UI_HIT_THREAD_STAGE_REMOVE:
    case UI_HIT_THREAD_MEDIA_PLAY:
    case UI_HIT_THREAD_MEDIA_SCRUB:
    case UI_HIT_THREAD_MEDIA_SAVE:
    case UI_HIT_WORKSPACE_TILE:
    case UI_HIT_WORKSPACE_ADD:
    case UI_HIT_USER_MENU_TOGGLE:
    case UI_HIT_WORKSPACE_INVITE_CREATE:
    case UI_HIT_MSG_PIN:
    case UI_HIT_MSG_MARK_UNREAD:
    case UI_HIT_MSG_COPY_LINK:
    case UI_HIT_PINS_OPEN:
    case UI_HIT_PINS_CLOSE:
    case UI_HIT_PIN_JUMP:
    case UI_HIT_PIN_UNPIN:
    case UI_HIT_UNREADS_VIEW:
    case UI_HIT_JUMP_UNREAD:
    case UI_HIT_READ_RECEIPTS_TOGGLE:
    case UI_HIT_LATER_VIEW:
    case UI_HIT_SCHEDULED_VIEW:
    case UI_HIT_LATER_TAB:
    case UI_HIT_BOOKMARK_JUMP:
    case UI_HIT_BOOKMARK_STATUS:
    case UI_HIT_BOOKMARK_REMOVE:
    case UI_HIT_REMINDER_SNOOZE:
    case UI_HIT_REMINDER_COMPLETE:
    case UI_HIT_REMINDER_RESTORE:
    case UI_HIT_REMINDER_REMOVE:
    case UI_HIT_REMINDER_JUMP:
    case UI_HIT_SCHEDULED_EDIT:
    case UI_HIT_SCHEDULED_SEND_NOW:
    case UI_HIT_SCHEDULED_CANCEL:
    case UI_HIT_MSG_SAVE_LATER:
    case UI_HIT_MSG_REMIND:
    case UI_HIT_MSG_FORWARD:
    case UI_HIT_MSG_QUOTE:
    case UI_HIT_MSG_TRANSLATE:
    case UI_HIT_MSG_MORE:
    case UI_HIT_SEND_LATER_MENU:
    case UI_HIT_SNIPPET_OPEN:
    case UI_HIT_SNIPPET_TOGGLE:
    case UI_HIT_SNIPPET_COPY:
    case UI_HIT_SNIPPET_SAVE:
    case UI_HIT_TRANSLATE_DISMISS:
    case UI_HIT_REMIND_PRESET:
    case UI_HIT_FORWARD_TARGET:
    case UI_HIT_KEY_NOTICE_DISMISS:
    case UI_HIT_STAGE_ERROR_DISMISS:
    case UI_HIT_SNIPPET_LANG_PREV:
    case UI_HIT_SNIPPET_LANG_NEXT:
    case UI_HIT_TRANSLATE_TOGGLE:
    case UI_HIT_TRANSLATE_CONFIGURE:
    case UI_HIT_ACCOUNT_ACTION:
    case UI_HIT_CHANNEL_ACTION:
    case UI_HIT_ADMIN_ACTION:
    case UI_HIT_APPS_ACTION:
    case UI_HIT_MSG_REPORT:
    case UI_HIT_POLISH_ACTION:
    case UI_HIT_USER_CARD: return 3;
    case UI_HIT_PICKER_PANEL:
    case UI_HIT_MODAL_PANEL:    return 2;
    case UI_HIT_MODAL_BACKDROP: return 1;
    case UI_HIT_NONE:           return 0;
    }
    return 0;
}

UiHit ui_hit_for_element(Clay_ElementId id) {
    UiHit hit = ui_hit_classify(id);
    if (ui_hit_priority(hit.kind) < 3 || hit.kind == UI_HIT_VIEWER_PANEL || hit.kind == UI_HIT_VIEWER_BACKDROP) {
        hit.kind = UI_HIT_NONE;
    }
    return hit;
}

float ui_avatar_crop_box_side(void) {
    Clay_ElementData data = Clay_GetElementData(CLAY_ID(MODAL_AVATAR_CROP_ID));
    return data.found ? data.boundingBox.width : 0.0f;
}

float ui_avatar_zoom_fraction_at(float x) {
    return ui_hit_fraction(CLAY_ID(MODAL_AVATAR_ZOOM_ID), x);
}

UiHit ui_hit_test(float x, float y) {
    (void)y;
    UiHit best = {0};
    Clay_ElementIdArray ids = Clay_GetPointerOverIds();
    for (int32_t i = 0; i < ids.length; i++) {
        UiHit hit = ui_hit_classify(ids.internalArray[i]);
        if (hit.kind == UI_HIT_MEDIA_SCRUB || hit.kind == UI_HIT_VIEWER_SCRUB ||
            hit.kind == UI_HIT_THREAD_MEDIA_SCRUB || hit.kind == UI_HIT_AVATAR_ZOOM) {
            hit.fraction = ui_hit_fraction(ids.internalArray[i], x);
        }
        if (ui_hit_priority(hit.kind) > ui_hit_priority(best.kind)) {
            best = hit;
        }
    }
    return best;
}
