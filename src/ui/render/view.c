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
#include "ui/components/navigation/cache_replaced_banner.h"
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
        cache_replaced_banner_layout(state, frame);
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
    clay_util_drop_stale_elements();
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

typedef struct {
    const char *label;
    UiHitKind kind;
    bool has_index;
} UiHitRule;

static UiHit ui_hit_match(const UiHitRule *rules, size_t count, Clay_ElementId id) {
    for (size_t i = 0; i < count; i++) {
        if (ui_id_is(id, rules[i].label)) {
            return (UiHit){.kind = rules[i].kind, .index = rules[i].has_index ? id.offset : 0u};
        }
    }
    return (UiHit){0};
}

static UiHit ui_hit_classify_text_field(Clay_ElementId id) {
    if (!ui_id_is(id, INPUT_BAR_FIELD_ID)) {
        return (UiHit){0};
    }
    if (id.offset >= (uint32_t)INPUT_FIELD_MODAL) {
        return (UiHit){.kind = UI_HIT_MODAL_FIELD, .index = id.offset - (uint32_t)INPUT_FIELD_MODAL};
    }
    if (id.offset == (uint32_t)INPUT_FIELD_THREAD) {
        return (UiHit){.kind = UI_HIT_THREAD_FIELD};
    }
    if (id.offset == (uint32_t)INPUT_FIELD_COMPOSER) {
        return (UiHit){.kind = UI_HIT_COMPOSER_FIELD};
    }
    return (UiHit){0};
}

static const UiHitRule PROFILE_HIT_RULES[] = {
    {SETTINGS_LINK_UNFURL_ID, UI_HIT_LINK_UNFURL_TOGGLE, false},
    {INPUT_BAR_FORMAT_TOGGLE_ID, UI_HIT_FORMAT_TOGGLE, false},
    {INPUT_BAR_FORMAT_BTN_ID, UI_HIT_FORMAT_APPLY, true},
    {INPUT_BAR_EDIT_CANCEL_ID, UI_HIT_EDIT_CANCEL, false},
    {INPUT_BAR_SEND_ID, UI_HIT_INPUT_SEND, false},
    {INPUT_BAR_MENTION_ID, UI_HIT_MENTION_INSERT, false},
    {INPUT_BAR_VIDEO_ID, UI_HIT_INPUT_VIDEO, false},
    {INPUT_BAR_MIC_ID, UI_HIT_INPUT_MIC, false},
    {INPUT_BAR_CODE_ID, UI_HIT_INPUT_CODE, false},
    {INPUT_BAR_STAGE_REMOVE_ID, UI_HIT_STAGE_REMOVE, true},
    {INPUT_BAR_STAGE_ERROR_DISMISS_ID, UI_HIT_STAGE_ERROR_DISMISS, true},
    {CHAT_FEED_REPLY_ID, UI_HIT_MSG_REPLY, true},
    {CHAT_FEED_THREAD_BAR_ID, UI_HIT_MSG_REPLY, true},
    {CHAT_FEED_EDIT_ID, UI_HIT_MSG_EDIT, true},
    {CHAT_FEED_DELETE_ID, UI_HIT_MSG_DELETE, true},
    {THREAD_PANEL_CLOSE_ID, UI_HIT_THREAD_CLOSE, false},
    {THREAD_PANEL_BROADCAST_ID, UI_HIT_THREAD_BROADCAST_TOGGLE, false},
    {THREAD_PANEL_ATTACH_ID, UI_HIT_THREAD_ATTACH, false},
    {THREAD_PANEL_EMOJI_ID, UI_HIT_THREAD_EMOJI_BUTTON, false},
    {THREAD_PANEL_FORMAT_TOGGLE_ID, UI_HIT_THREAD_FORMAT_TOGGLE, false},
    {THREAD_PANEL_FORMAT_BTN_ID, UI_HIT_THREAD_FORMAT_APPLY, true},
    {THREAD_PANEL_SEND_ID, UI_HIT_THREAD_SEND, false},
    {THREAD_PANEL_MENTION_ID, UI_HIT_THREAD_MENTION_INSERT, false},
    {THREAD_PANEL_STAGE_REMOVE_ID, UI_HIT_THREAD_STAGE_REMOVE, true},
    {THREAD_PANEL_MEDIA_PLAY_ID, UI_HIT_THREAD_MEDIA_PLAY, true},
    {THREAD_PANEL_MEDIA_BOX_ID, UI_HIT_THREAD_MEDIA_PLAY, true},
    {THREAD_PANEL_MEDIA_SCRUB_ID, UI_HIT_THREAD_MEDIA_SCRUB, true},
    {THREAD_PANEL_MEDIA_SAVE_ID, UI_HIT_THREAD_MEDIA_SAVE, true},
    {THREAD_PANEL_MEDIA_EXPAND_ID, UI_HIT_THREAD_MEDIA_EXPAND, true},
    {THREAD_PANEL_REACTION_ID, UI_HIT_THREAD_REACTION, true},
    {THREAD_PANEL_ADD_REACT_ID, UI_HIT_THREAD_ADD_REACTION, true},
    {SIDEBAR_THREADS_ID, UI_HIT_THREADS_VIEW, false},
    {THREADS_VIEW_ITEM_ID, UI_HIT_THREADS_ITEM, true},
    {MODAL_SIGN_OUT_ID, UI_HIT_SIGN_OUT, false},
    {MODAL_AVATAR_PICK_ID, UI_HIT_AVATAR_PICK, false},
    {MODAL_AVATAR_REMOVE_ID, UI_HIT_AVATAR_REMOVE, false},
    {MODAL_AVATAR_CROP_ID, UI_HIT_AVATAR_CROP, false},
    {MODAL_AVATAR_ZOOM_ID, UI_HIT_AVATAR_ZOOM, false},
    {MODAL_AVATAR_ZOOM_STEP_ID, UI_HIT_AVATAR_ZOOM_STEP, true},
    {SIDEBAR_PROFILE_ID, UI_HIT_PROFILE_OPEN, false},
    {SIDEBAR_SETTINGS_ID, UI_HIT_SETTINGS_OPEN, false},
    {SETTINGS_TAB_ID, UI_HIT_SETTINGS_TAB, true},
    {SETTINGS_THEME_PRESET_ID, UI_HIT_THEME_SELECT_PRESET, true},
    {SETTINGS_THEME_CUSTOM_ID, UI_HIT_THEME_SELECT_CUSTOM, true},
    {SETTINGS_THEME_IMPORT_ID, UI_HIT_THEME_IMPORT, false},
    {SETTINGS_ZOOM_OUT_ID, UI_HIT_ZOOM_OUT, false},
    {SETTINGS_ZOOM_IN_ID, UI_HIT_ZOOM_IN, false},
    {SETTINGS_ZOOM_RESET_ID, UI_HIT_ZOOM_RESET, false},
    {SETTINGS_DENSITY_ID, UI_HIT_DENSITY_SET, true},
    {SETTINGS_REDUCED_MOTION_ID, UI_HIT_REDUCED_MOTION_TOGGLE, false},
    {MODAL_CLOSE_ID, UI_HIT_MODAL_CLOSE, false},
    {WELCOME_MODE_ID, UI_HIT_AUTH_MODE, true},
    {SETTINGS_READ_RECEIPTS_ID, UI_HIT_READ_RECEIPTS_TOGGLE, false},
    {MEMBER_LIST_ROW_ID, UI_HIT_MEMBER, true},
    {SIDEBAR_NEW_DM_ID, UI_HIT_NEW_DM, false},
};

static UiHit ui_hit_classify_profile(Clay_ElementId id) {
    return ui_hit_match(PROFILE_HIT_RULES, sizeof(PROFILE_HIT_RULES) / sizeof(PROFILE_HIT_RULES[0]), id);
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

static const UiHitRule PRODUCTIVITY_HIT_RULES[] = {
    {CHAT_FEED_PIN_ID, UI_HIT_MSG_PIN, true},
    {CHAT_FEED_MARK_UNREAD_ID, UI_HIT_MSG_MARK_UNREAD, true},
    {CHAT_FEED_COPY_LINK_ID, UI_HIT_MSG_COPY_LINK, true},
    {CHAT_FEED_JUMP_UNREAD_ID, UI_HIT_JUMP_UNREAD, true},
    {CHANNEL_HEADER_PINS_ID, UI_HIT_PINS_OPEN, true},
    {PINS_PANEL_CLOSE_ID, UI_HIT_PINS_CLOSE, true},
    {PINS_PANEL_JUMP_ID, UI_HIT_PIN_JUMP, true},
    {PINS_PANEL_UNPIN_ID, UI_HIT_PIN_UNPIN, true},
    {SIDEBAR_UNREADS_ID, UI_HIT_UNREADS_VIEW, true},
    {SIDEBAR_LATER_ID, UI_HIT_LATER_VIEW, true},
    {SIDEBAR_SCHEDULED_ID, UI_HIT_SCHEDULED_VIEW, true},
    {PROD_LATER_TAB_ID, UI_HIT_LATER_TAB, true},
    {PROD_BOOKMARK_JUMP_ID, UI_HIT_BOOKMARK_JUMP, true},
    {PROD_BOOKMARK_STATUS_ID, UI_HIT_BOOKMARK_STATUS, true},
    {PROD_BOOKMARK_REMOVE_ID, UI_HIT_BOOKMARK_REMOVE, true},
    {PROD_REMINDER_SNOOZE_ID, UI_HIT_REMINDER_SNOOZE, true},
    {PROD_REMINDER_COMPLETE_ID, UI_HIT_REMINDER_COMPLETE, true},
    {PROD_REMINDER_RESTORE_ID, UI_HIT_REMINDER_RESTORE, true},
    {PROD_REMINDER_REMOVE_ID, UI_HIT_REMINDER_REMOVE, true},
    {PROD_REMINDER_JUMP_ID, UI_HIT_REMINDER_JUMP, true},
    {PROD_SCHEDULED_EDIT_ID, UI_HIT_SCHEDULED_EDIT, true},
    {PROD_SCHEDULED_SEND_NOW_ID, UI_HIT_SCHEDULED_SEND_NOW, true},
    {PROD_SCHEDULED_CANCEL_ID, UI_HIT_SCHEDULED_CANCEL, true},
    {CHAT_FEED_SAVE_LATER_ID, UI_HIT_MSG_SAVE_LATER, true},
    {CHAT_FEED_REMIND_ID, UI_HIT_MSG_REMIND, true},
    {CHAT_FEED_FORWARD_ID, UI_HIT_MSG_FORWARD, true},
    {CHAT_FEED_QUOTE_ID, UI_HIT_MSG_QUOTE, true},
    {CHAT_FEED_TRANSLATE_ID, UI_HIT_MSG_TRANSLATE, true},
    {CHAT_FEED_MORE_ID, UI_HIT_MSG_MORE, true},
    {CHAT_FEED_REPORT_ID, UI_HIT_MSG_REPORT, true},
    {INPUT_BAR_SEND_LATER_ID, UI_HIT_SEND_LATER_MENU, true},
    {INPUT_BAR_SEND_LATER_PRESET_ID, UI_HIT_SEND_LATER_PRESET, true},
    {INPUT_BAR_SNIPPET_ID, UI_HIT_SNIPPET_OPEN, true},
    {CHAT_FEED_SNIPPET_TOGGLE_ID, UI_HIT_SNIPPET_TOGGLE, true},
    {CHAT_FEED_SNIPPET_COPY_ID, UI_HIT_SNIPPET_COPY, true},
    {CHAT_FEED_SNIPPET_SAVE_ID, UI_HIT_SNIPPET_SAVE, true},
    {CHAT_FEED_TRANSLATE_DISMISS_ID, UI_HIT_TRANSLATE_DISMISS, true},
    {MODAL_REMIND_PRESET_ID, UI_HIT_REMIND_PRESET, true},
    {MODAL_FORWARD_TARGET_ID, UI_HIT_FORWARD_TARGET, true},
    {KEY_NOTICE_DISMISS_ID, UI_HIT_KEY_NOTICE_DISMISS, true},
    {CACHE_REPLACED_DISMISS_ID, UI_HIT_CACHE_NOTICE_DISMISS, false},
    {MODAL_SNIPPET_LANG_PREV_ID, UI_HIT_SNIPPET_LANG_PREV, true},
    {MODAL_SNIPPET_LANG_NEXT_ID, UI_HIT_SNIPPET_LANG_NEXT, true},
    {SETTINGS_TRANSLATE_TOGGLE_ID, UI_HIT_TRANSLATE_TOGGLE, true},
    {SETTINGS_TRANSLATE_CONFIG_ID, UI_HIT_TRANSLATE_CONFIGURE, true},
};

static UiHit ui_hit_classify_productivity(Clay_ElementId id) {
    return ui_hit_match(PRODUCTIVITY_HIT_RULES, sizeof(PRODUCTIVITY_HIT_RULES) / sizeof(PRODUCTIVITY_HIT_RULES[0]), id);
}

static const UiHitRule CALL_HIT_RULES[] = {
    {CHANNEL_HEADER_HUDDLE_ID, UI_HIT_HUDDLE_TOGGLE, false},
    {HUDDLE_BAR_MUTE_ID, UI_HIT_HUDDLE_MUTE, false},
    {HUDDLE_BAR_VIDEO_ID, UI_HIT_HUDDLE_VIDEO, false},
    {HUDDLE_BAR_SCREEN_ID, UI_HIT_HUDDLE_SCREEN, false},
    {HUDDLE_BAR_RECORD_ID, UI_HIT_HUDDLE_RECORD, false},
    {HUDDLE_BAR_BLUR_ID, UI_HIT_HUDDLE_BLUR, false},
    {SETTINGS_CALL_BLUR_ID, UI_HIT_HUDDLE_BLUR, false},
    {HUDDLE_BAR_CAPTIONS_ID, UI_HIT_HUDDLE_CAPTIONS, false},
    {SETTINGS_CALL_CAPTIONS_ID, UI_HIT_HUDDLE_CAPTIONS, false},
    {HUDDLE_BAR_CAPTIONS_MODEL_ID, UI_HIT_CAPTIONS_MODEL, false},
    {SETTINGS_CAPTIONS_MODEL_ID, UI_HIT_CAPTIONS_MODEL, false},
    {HUDDLE_BAR_THREAD_ID, UI_HIT_HUDDLE_THREAD, false},
    {HUDDLE_BAR_LEAVE_ID, UI_HIT_HUDDLE_LEAVE, false},
    {CHANNEL_HEADER_CALL_ID, UI_HIT_CALL_VOICE, false},
    {CHANNEL_HEADER_VIDEO_ID, UI_HIT_CALL_VIDEO, false},
    {CHANNEL_HEADER_DEVICES_ID, UI_HIT_CALL_DEVICES, false},
    {CALL_BAR_DEVICES_ID, UI_HIT_CALL_DEVICES, false},
    {CALL_BAR_ACCEPT_ID, UI_HIT_CALL_ACCEPT, false},
    {CALL_BAR_ACCEPT_VIDEO_ID, UI_HIT_CALL_ACCEPT_VIDEO, false},
    {CALL_BAR_DECLINE_ID, UI_HIT_CALL_DECLINE, false},
    {CALL_BAR_MUTE_ID, UI_HIT_CALL_MUTE, false},
    {CALL_BAR_CAM_ID, UI_HIT_CALL_CAMERA, false},
    {CALL_BAR_SCREEN_ID, UI_HIT_CALL_SCREEN, false},
    {CALL_BAR_BLUR_ID, UI_HIT_CALL_BLUR, false},
    {CALL_BAR_HANGUP_ID, UI_HIT_CALL_HANGUP, false},
    {CALL_BAR_DRAW_ID, UI_HIT_CALL_DRAW, false},
    {CALL_BAR_CLEAR_DRAWINGS_ID, UI_HIT_CALL_CLEAR_DRAWINGS, false},
    {CALL_BAR_SHARED_SCREEN_ID, UI_HIT_CALL_SHARED_SCREEN, false},
    {CALL_BAR_RELAY_ID, UI_HIT_CALL_RELAY, false},
    {MODAL_CALL_RELAY_ID, UI_HIT_CALL_RELAY, false},
    {MODAL_CALL_MIC_ID, UI_HIT_CALL_PICK_MIC, true},
    {MODAL_CALL_SPEAKER_ID, UI_HIT_CALL_PICK_SPEAKER, true},
    {MODAL_CALL_CAMERA_ID, UI_HIT_CALL_PICK_CAMERA, true},
};

static UiHit ui_hit_classify_call(Clay_ElementId id) {
    return ui_hit_match(CALL_HIT_RULES, sizeof(CALL_HIT_RULES) / sizeof(CALL_HIT_RULES[0]), id);
}

static const UiHitRule MAIN_HIT_RULES[] = {
    {SIDEBAR_ROW_ID, UI_HIT_CHANNEL, true},
    {UNREADS_VIEW_ITEM_ID, UI_HIT_CHANNEL, true},
    {ACTIVITY_BAR_TILE_ID, UI_HIT_WORKSPACE_TILE, true},
    {ACTIVITY_BAR_ADD_ID, UI_HIT_WORKSPACE_ADD, false},
    {ACTIVITY_BAR_USER_ID, UI_HIT_USER_MENU_TOGGLE, false},
    {SETTINGS_INVITE_LINK_ID, UI_HIT_WORKSPACE_INVITE_CREATE, false},
    {SIDEBAR_NEW_CHANNEL_ID, UI_HIT_NEW_CHANNEL, false},
    {CHANNEL_HEADER_INVITE_ID, UI_HIT_INVITE, false},
    {CHANNEL_HEADER_TRUST_KEY_ID, UI_HIT_E2EE_TRUST_KEY, false},
    {MODAL_SUBMIT_ID, UI_HIT_MODAL_SUBMIT, false},
    {MODAL_CANCEL_ID, UI_HIT_MODAL_CANCEL, false},
    {MODAL_PANEL_ID, UI_HIT_MODAL_PANEL, false},
    {MODAL_BACKDROP_ID, UI_HIT_MODAL_BACKDROP, false},
    {INPUT_BAR_ATTACH_ID, UI_HIT_ATTACH, false},
    {CHAT_FEED_MEDIA_PLAY_ID, UI_HIT_MEDIA_PLAY, true},
    {CHAT_FEED_MEDIA_BOX_ID, UI_HIT_MEDIA_PLAY, true},
    {CHAT_FEED_MEDIA_SCRUB_ID, UI_HIT_MEDIA_SCRUB, true},
    {CHAT_FEED_MEDIA_SAVE_ID, UI_HIT_MEDIA_SAVE, true},
    {ACCOUNT_ACTION_ID, UI_HIT_ACCOUNT_ACTION, true},
    {CHANNEL_ACTION_ID, UI_HIT_CHANNEL_ACTION, true},
    {APPS_ACTION_ID, UI_HIT_APPS_ACTION, true},
    {POLISH_ACTION_ID, UI_HIT_POLISH_ACTION, true},
    {ADMIN_ACTION_ID, UI_HIT_ADMIN_ACTION, true},
    {ACCOUNT_USER_ID, UI_HIT_USER_CARD, true},
};

static UiHit ui_hit_classify_main(Clay_ElementId id) {
    if (ui_id_is(id, KEY_NOTICE_TRUST_KEY_ID)) {
        return (UiHit){.kind = UI_HIT_E2EE_TRUST_KEY, .index = id.offset + 1u};
    }
    return ui_hit_match(MAIN_HIT_RULES, sizeof(MAIN_HIT_RULES) / sizeof(MAIN_HIT_RULES[0]), id);
}

typedef UiHit (*UiHitClassifier)(Clay_ElementId id);

static const UiHitClassifier HIT_CLASSIFIERS[] = {
    ui_hit_classify_main,
    ui_hit_classify_text_field,
    ui_hit_classify_profile,
    ui_hit_classify_emoji,
    ui_hit_classify_viewer,
    ui_hit_classify_call,
    ui_hit_classify_group,
    ui_hit_classify_productivity,
};

static UiHit ui_hit_classify(Clay_ElementId id) {
    for (size_t i = 0; i < sizeof(HIT_CLASSIFIERS) / sizeof(HIT_CLASSIFIERS[0]); i++) {
        UiHit hit = HIT_CLASSIFIERS[i](id);
        if (hit.kind != UI_HIT_NONE) {
            return hit;
        }
    }
    return (UiHit){0};
}

static float ui_hit_fraction(Clay_ElementId id, float x) {
    Clay_ElementData data = Clay_GetElementData(id);
    if (!data.found || data.boundingBox.width <= 0.0f) {
        return 0.0f;
    }
    float f = (x - data.boundingBox.x) / data.boundingBox.width;
    return (f < 0.0f) ? 0.0f : ((f > 1.0f) ? 1.0f : f);
}

typedef enum {
    HIT_PRIORITY_NONE,
    HIT_PRIORITY_BACKDROP,
    HIT_PRIORITY_PANEL,
    HIT_PRIORITY_CONTROL,
    HIT_PRIORITY_OVERLAY_CONTROL,
    HIT_PRIORITY_VIEWER_BACKDROP,
    HIT_PRIORITY_VIEWER_PANEL,
    HIT_PRIORITY_VIEWER_CONTROL,
} UiHitPriority;

static UiHitPriority ui_hit_priority(UiHitKind kind) {
    switch (kind) {
    case UI_HIT_NONE:
        return HIT_PRIORITY_NONE;
    case UI_HIT_MODAL_BACKDROP:
        return HIT_PRIORITY_BACKDROP;
    case UI_HIT_PICKER_PANEL:
    case UI_HIT_MODAL_PANEL:
        return HIT_PRIORITY_PANEL;
    case UI_HIT_MEDIA_EXPAND:
    case UI_HIT_THREAD_MEDIA_EXPAND:
    case UI_HIT_SEND_LATER_PRESET:
        return HIT_PRIORITY_OVERLAY_CONTROL;
    case UI_HIT_VIEWER_BACKDROP:
        return HIT_PRIORITY_VIEWER_BACKDROP;
    case UI_HIT_VIEWER_PICTURE:
    case UI_HIT_VIEWER_PANEL:
        return HIT_PRIORITY_VIEWER_PANEL;
    case UI_HIT_VIEWER_PLAY:
    case UI_HIT_VIEWER_SCRUB:
    case UI_HIT_VIEWER_CLOSE:
    case UI_HIT_VIEWER_FULLSCREEN:
    case UI_HIT_VIEWER_SAVE:
        return HIT_PRIORITY_VIEWER_CONTROL;
    default:
        return HIT_PRIORITY_CONTROL;
    }
}

UiHit ui_hit_for_element(Clay_ElementId id) {
    UiHit hit = ui_hit_classify(id);
    if (ui_hit_priority(hit.kind) < HIT_PRIORITY_CONTROL || hit.kind == UI_HIT_VIEWER_PANEL || hit.kind == UI_HIT_VIEWER_BACKDROP) {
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

bool ui_call_screen_point(float x, float y, float *out_norm_x, float *out_norm_y) {
    Clay_ElementData data = Clay_GetElementData(CLAY_ID(CALL_BAR_SHARED_SCREEN_ID));
    if (!data.found || data.boundingBox.width <= 0.0f || data.boundingBox.height <= 0.0f) {
        return false;
    }
    *out_norm_x = SDL_clamp((x - data.boundingBox.x) / data.boundingBox.width, 0.0f, 1.0f);
    *out_norm_y = SDL_clamp((y - data.boundingBox.y) / data.boundingBox.height, 0.0f, 1.0f);
    return true;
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
