#include "core/log.h"
#include "ui/app/input/app_input_internal.h"
#include "ui/render/view.h"

static bool app_hit_is_picker(UiHitKind kind) {
    return kind == UI_HIT_EMOJI_BUTTON || kind == UI_HIT_THREAD_EMOJI_BUTTON ||
           kind == UI_HIT_PICKER_PANEL || kind == UI_HIT_PICKER_TAB ||
           kind == UI_HIT_PICKER_ITEM || kind == UI_HIT_PICKER_ADD_EMOTE ||
           kind == UI_HIT_ADD_REACTION || kind == UI_HIT_THREAD_ADD_REACTION;
}

static void app_click_dismiss_popups(AppState *state, const UiHit *hit) {
    if (state->is_picker_open && !app_hit_is_picker(hit->kind)) {
        app_emoji_close_picker(state);
    }
    if (state->prod.b != NULL && state->prod.b->is_send_later_menu_open &&
        hit->kind != UI_HIT_SEND_LATER_MENU && hit->kind != UI_HIT_SEND_LATER_PRESET) {
        state->prod.b->is_send_later_menu_open = false;
    }
    bool is_profile_menu_hit = hit->kind == UI_HIT_ACCOUNT_ACTION && (hit->index >> 16) == ACCT_ACT_PROFILE_MENU;
    if (state->notify.is_profile_menu_open && !is_profile_menu_hit) {
        state->notify.is_profile_menu_open = false;
        state->needs_redraw = true;
    }
    if (state->notify.is_user_menu_open && hit->kind != UI_HIT_USER_MENU_TOGGLE) {
        state->notify.is_user_menu_open = false;
        state->needs_redraw = true;
    }
    if (state->prod.b != NULL && state->prod.b->msg_menu_message_id != 0 && hit->kind != UI_HIT_MSG_MORE) {
        state->prod.b->msg_menu_message_id = 0;
        state->needs_redraw = true;
    }
}

static bool app_click_route(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_WORKSPACE_TILE: case UI_HIT_WORKSPACE_ADD: case UI_HIT_WORKSPACE_INVITE_CREATE:
    case UI_HIT_USER_MENU_TOGGLE:
    case UI_HIT_CHANNEL: case UI_HIT_NEW_CHANNEL: case UI_HIT_NEW_DM: case UI_HIT_MEMBER:
    case UI_HIT_USER_CARD: case UI_HIT_INVITE: case UI_HIT_E2EE_TRUST_KEY: case UI_HIT_SEARCH_OPEN:
    case UI_HIT_SEARCH_RESULT: case UI_HIT_MEMBERS_OPEN: case UI_HIT_MEMBER_REMOVE:
    case UI_HIT_LEAVE_CHANNEL: case UI_HIT_UNREADS_VIEW: case UI_HIT_JUMP_UNREAD:
        return app_click_nav(state, hit);
    case UI_HIT_ACCOUNT_ACTION: case UI_HIT_CHANNEL_ACTION: case UI_HIT_POLISH_ACTION:
    case UI_HIT_ADMIN_ACTION:
        return app_click_panel_action(state, hit);
    case UI_HIT_MODAL_CLOSE: case UI_HIT_MODAL_SUBMIT: case UI_HIT_MODAL_CANCEL: case UI_HIT_MODAL_BACKDROP:
    case UI_HIT_MODAL_PANEL: case UI_HIT_MODAL_FIELD: case UI_HIT_AUTH_MODE: case UI_HIT_PROFILE_OPEN:
    case UI_HIT_SETTINGS_OPEN: case UI_HIT_SETTINGS_TAB: case UI_HIT_AVATAR_PICK: case UI_HIT_AVATAR_REMOVE:
    case UI_HIT_AVATAR_CROP: case UI_HIT_AVATAR_ZOOM: case UI_HIT_AVATAR_ZOOM_STEP: case UI_HIT_SIGN_OUT:
        return app_click_modal(state, hit);
    case UI_HIT_THEME_SELECT_PRESET: case UI_HIT_THEME_SELECT_CUSTOM: case UI_HIT_THEME_IMPORT:
    case UI_HIT_ZOOM_OUT: case UI_HIT_ZOOM_IN: case UI_HIT_ZOOM_RESET: case UI_HIT_DENSITY_SET:
    case UI_HIT_REDUCED_MOTION_TOGGLE: case UI_HIT_LINK_UNFURL_TOGGLE: case UI_HIT_READ_RECEIPTS_TOGGLE:
    case UI_HIT_TRANSLATE_TOGGLE: case UI_HIT_TRANSLATE_CONFIGURE:
        return app_click_prefs(state, hit);
    case UI_HIT_FORMAT_TOGGLE: case UI_HIT_FORMAT_APPLY: case UI_HIT_INPUT_SEND: case UI_HIT_MENTION_INSERT:
    case UI_HIT_INPUT_CODE: case UI_HIT_STAGE_REMOVE: case UI_HIT_EDIT_CANCEL: case UI_HIT_COMPOSER_FIELD:
    case UI_HIT_ATTACH: case UI_HIT_EMOJI_BUTTON: case UI_HIT_AUTOCOMPLETE: case UI_HIT_SEND_LATER_MENU:
    case UI_HIT_SEND_LATER_PRESET: case UI_HIT_SNIPPET_OPEN: case UI_HIT_KEY_NOTICE_DISMISS:
    case UI_HIT_CACHE_NOTICE_DISMISS:
    case UI_HIT_STAGE_ERROR_DISMISS:
        return app_click_composer(state, hit);
    case UI_HIT_PICKER_PANEL: case UI_HIT_PICKER_TAB: case UI_HIT_PICKER_ITEM: case UI_HIT_PICKER_ADD_EMOTE:
        return app_click_picker(state, hit);
    case UI_HIT_MSG_REPLY: case UI_HIT_MSG_EDIT: case UI_HIT_MSG_DELETE: case UI_HIT_MSG_PIN:
    case UI_HIT_MSG_MARK_UNREAD: case UI_HIT_MSG_COPY_LINK: case UI_HIT_MSG_SAVE_LATER:
    case UI_HIT_MSG_REMIND: case UI_HIT_MSG_FORWARD: case UI_HIT_MSG_QUOTE: case UI_HIT_MSG_TRANSLATE:
    case UI_HIT_MSG_MORE: case UI_HIT_MSG_REPORT: case UI_HIT_REACTION: case UI_HIT_ADD_REACTION:
    case UI_HIT_TRANSLATE_DISMISS: case UI_HIT_APPS_ACTION:
        return app_click_message(state, hit);
    case UI_HIT_MEDIA_PLAY: case UI_HIT_MEDIA_EXPAND: case UI_HIT_MEDIA_SCRUB: case UI_HIT_MEDIA_SAVE:
    case UI_HIT_SNIPPET_TOGGLE: case UI_HIT_SNIPPET_COPY: case UI_HIT_SNIPPET_SAVE:
    case UI_HIT_VIEWER_BACKDROP: case UI_HIT_VIEWER_CLOSE: case UI_HIT_VIEWER_PANEL:
    case UI_HIT_VIEWER_PICTURE: case UI_HIT_VIEWER_PLAY: case UI_HIT_VIEWER_SCRUB:
    case UI_HIT_VIEWER_FULLSCREEN: case UI_HIT_VIEWER_SAVE:
        return app_click_media(state, hit);
    case UI_HIT_THREAD_CLOSE: case UI_HIT_THREAD_BROADCAST_TOGGLE: case UI_HIT_THREAD_REACTION:
    case UI_HIT_THREAD_ADD_REACTION: case UI_HIT_THREAD_MEDIA_PLAY: case UI_HIT_THREAD_MEDIA_SCRUB:
    case UI_HIT_THREAD_MEDIA_SAVE: case UI_HIT_THREAD_MEDIA_EXPAND: case UI_HIT_THREADS_VIEW:
    case UI_HIT_THREADS_ITEM:
        return app_click_thread(state, hit);
    case UI_HIT_THREAD_FIELD: case UI_HIT_THREAD_MENTION_INSERT: case UI_HIT_THREAD_EMOJI_BUTTON:
    case UI_HIT_THREAD_ATTACH: case UI_HIT_THREAD_FORMAT_TOGGLE: case UI_HIT_THREAD_FORMAT_APPLY:
    case UI_HIT_THREAD_SEND: case UI_HIT_THREAD_STAGE_REMOVE:
        return app_click_thread_composer(state, hit);
    case UI_HIT_CALL_VOICE: case UI_HIT_CALL_VIDEO: case UI_HIT_CALL_ACCEPT: case UI_HIT_CALL_ACCEPT_VIDEO:
    case UI_HIT_CALL_DECLINE: case UI_HIT_CALL_MUTE: case UI_HIT_CALL_CAMERA: case UI_HIT_CALL_SCREEN:
    case UI_HIT_CALL_BLUR: case UI_HIT_CALL_HANGUP: case UI_HIT_CALL_DEVICES: case UI_HIT_CALL_RELAY:
    case UI_HIT_CALL_PICK_MIC: case UI_HIT_CALL_PICK_SPEAKER: case UI_HIT_CALL_PICK_CAMERA:
    case UI_HIT_CALL_DRAW: case UI_HIT_CALL_CLEAR_DRAWINGS: case UI_HIT_CALL_SHARED_SCREEN:
    case UI_HIT_INPUT_VIDEO: case UI_HIT_INPUT_MIC:
        return app_click_call(state, hit);
    case UI_HIT_HUDDLE_TOGGLE: case UI_HIT_HUDDLE_MUTE: case UI_HIT_HUDDLE_VIDEO: case UI_HIT_HUDDLE_SCREEN:
    case UI_HIT_HUDDLE_RECORD: case UI_HIT_HUDDLE_BLUR: case UI_HIT_HUDDLE_CAPTIONS:
    case UI_HIT_CAPTIONS_MODEL:
    case UI_HIT_HUDDLE_THREAD: case UI_HIT_HUDDLE_LEAVE:
        return app_click_huddle(state, hit);
    case UI_HIT_PINS_OPEN: case UI_HIT_PINS_CLOSE: case UI_HIT_PIN_JUMP: case UI_HIT_PIN_UNPIN:
    case UI_HIT_LATER_VIEW: case UI_HIT_SCHEDULED_VIEW: case UI_HIT_LATER_TAB: case UI_HIT_BOOKMARK_JUMP:
    case UI_HIT_BOOKMARK_STATUS: case UI_HIT_BOOKMARK_REMOVE: case UI_HIT_REMINDER_SNOOZE:
    case UI_HIT_REMINDER_COMPLETE: case UI_HIT_REMINDER_RESTORE: case UI_HIT_REMINDER_REMOVE:
    case UI_HIT_REMINDER_JUMP:
    case UI_HIT_SCHEDULED_EDIT: case UI_HIT_SCHEDULED_SEND_NOW: case UI_HIT_SCHEDULED_CANCEL:
    case UI_HIT_REMIND_PRESET: case UI_HIT_FORWARD_TARGET: case UI_HIT_SNIPPET_LANG_PREV:
    case UI_HIT_SNIPPET_LANG_NEXT:
        return app_click_productivity(state, hit);
    case UI_HIT_NONE:
        return true;
    }
    return false;
}

bool app_click_dispatch(AppState *state, const UiHit *hit) {
    selection_clear(&state->selection);
    app_click_dismiss_popups(state, hit);
    bool handled = app_click_route(state, hit);
    if (!handled) {
        LOG_WARN("click kind %d has no handler", (int)hit->kind);
    }
    state->needs_redraw = true;
    return handled;
}

void app_handle_click(AppState *state, const UiHit *hit) {
    (void)app_click_dispatch(state, hit);
}

static bool app_press_feed_target(AppState *state, float x, float y, uint32_t clicks, Arena *frame) {
    if (state->modal != MODAL_NONE || state->threads_view.is_active) {
        return false;
    }
    StrSlice link_url = {0};
    StrSlice copy_code = {0};
    if (clicks == 1u && ui_feed_rich_click(state, x, y, frame, &link_url, &copy_code)) {
        if (copy_code.len > 0) {
            app_copy_code_block(copy_code);
            return true;
        }
        if (link_url.len > 0) {
            app_open_link(state, link_url);
            return true;
        }
    }
    FeedTextHit text = ui_feed_text_hit(state, x, y, false, frame);
    if (text.found) {
        app_select_begin(state, text.message_id, text.offset, clicks);
        return true;
    }
    return false;
}

UiHit app_handle_pointer_press(AppState *state, float x, float y, uint32_t clicks, bool is_shift, Arena *frame) {
    app_sidebar_drag_cancel(state);
    app_avatar_drag_end(state);
    app_call_draw_end(state);
    Clay_SetPointerState((Clay_Vector2){x, y}, true);
    UiHit hit = ui_hit_test(x, y);
    UiHit resolved = hit;
    size_t offset = 0;
    if (hit.kind == UI_HIT_MODAL_FIELD) {
        app_handle_click(state, &hit);
        hit.kind = UI_HIT_MODAL_PANEL;
    } else if (hit.kind == UI_HIT_COMPOSER_FIELD || hit.kind == UI_HIT_THREAD_FIELD) {
        app_handle_click(state, &hit);
        hit.kind = UI_HIT_NONE;
    }
    bool is_open_area = hit.kind == UI_HIT_NONE || hit.kind == UI_HIT_MODAL_PANEL;
    if (is_open_area && ui_input_text_hit(state, x, y, false, frame, &offset)) {
        app_input_press(state, offset, clicks, is_shift);
        return resolved;
    }
    if (hit.kind == UI_HIT_NONE && app_press_feed_target(state, x, y, clicks, frame)) {
        return resolved;
    }
    uint64_t drag_channel_id = 0;
    if (hit.kind == UI_HIT_CHANNEL && state->modal == MODAL_NONE && !state->viewer.is_open &&
        hit.index < state->dir.channel_count && ui_sidebar_is_over_row(hit.index)) {
        drag_channel_id = state->dir.channels[hit.index].id;
    }
    app_handle_click(state, &hit);
    if (drag_channel_id != 0) {
        app_sidebar_drag_begin(state, drag_channel_id, x, y);
    } else if (hit.kind == UI_HIT_AVATAR_CROP) {
        app_avatar_drag_begin(state, AVATAR_DRAG_PAN, x, y);
    } else if (hit.kind == UI_HIT_AVATAR_ZOOM) {
        app_avatar_drag_begin(state, AVATAR_DRAG_ZOOM, x, y);
    } else if (hit.kind == UI_HIT_CALL_SHARED_SCREEN) {
        app_call_draw_begin(state, x, y);
    }
    return resolved;
}

void app_handle_pointer_drag(AppState *state, float x, float y, Arena *frame) {
    if (app_sidebar_drag_is_armed(state)) {
        app_sidebar_drag_update(state, x, y, frame);
    }
    if (app_avatar_drag_is_active(state)) {
        app_avatar_drag_update(state, x, y);
    }
    if (app_call_draw_is_active(state)) {
        app_call_draw_update(state, x, y);
    }
}

bool app_handle_pointer_wheel(AppState *state, float x, float y, float notches) {
    if (!app_avatar_crop_is_open(state)) {
        return false;
    }
    Clay_SetPointerState((Clay_Vector2){x, y}, false);
    if (ui_hit_test(x, y).kind != UI_HIT_AVATAR_CROP) {
        return false;
    }
    app_avatar_crop_wheel(state, notches);
    return true;
}

void app_handle_pointer_release(AppState *state, float x, float y, Arena *frame) {
    if (app_sidebar_drag_is_armed(state)) {
        app_sidebar_drag_update(state, x, y, frame);
        (void)app_sidebar_drag_commit(state, frame);
    }
    if (app_avatar_drag_is_active(state)) {
        app_avatar_drag_update(state, x, y);
        app_avatar_drag_end(state);
    }
    if (app_call_draw_is_active(state)) {
        app_call_draw_update(state, x, y);
        app_call_draw_end(state);
    }
    app_select_release(state);
}
