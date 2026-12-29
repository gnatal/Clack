#include "ui/app/input/app_input_internal.h"

bool app_click_call(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_CALL_VOICE:        app_call_start(state, false); break;
    case UI_HIT_CALL_VIDEO:        app_call_start(state, true); break;
    case UI_HIT_CALL_ACCEPT:       app_call_accept(state, false); break;
    case UI_HIT_CALL_ACCEPT_VIDEO: app_call_accept(state, true); break;
    case UI_HIT_CALL_DECLINE:      app_call_hangup(state, PROTO_CALL_END_DECLINED); break;
    case UI_HIT_CALL_MUTE:         app_call_toggle_mute(state); break;
    case UI_HIT_CALL_CAMERA:       app_call_toggle_camera(state); break;
    case UI_HIT_CALL_SCREEN:       app_call_toggle_screen_share(state); break;
    case UI_HIT_CALL_BLUR:         app_call_toggle_blur(state); break;
    case UI_HIT_CALL_HANGUP:       app_call_hangup(state, PROTO_CALL_END_NORMAL); break;
    case UI_HIT_CALL_DEVICES:      app_modal_open(state, MODAL_CALL_DEVICES); break;
    case UI_HIT_CALL_RELAY:        app_call_toggle_relay_only(state); break;
    case UI_HIT_CALL_PICK_MIC:     app_call_select_mic(state, hit->index); break;
    case UI_HIT_CALL_PICK_SPEAKER: app_call_select_speaker(state, hit->index); break;
    case UI_HIT_CALL_PICK_CAMERA:  app_call_select_camera(state, hit->index); break;
    case UI_HIT_CALL_DRAW:           app_call_toggle_draw(state); break;
    case UI_HIT_CALL_CLEAR_DRAWINGS: app_call_clear_drawings(state); break;
    case UI_HIT_CALL_SHARED_SCREEN:  break;
    case UI_HIT_INPUT_VIDEO:
        if (state->call.state == CALL_STATE_IDLE) {
            app_call_start(state, true);
        } else {
            app_call_toggle_camera(state);
        }
        break;
    case UI_HIT_INPUT_MIC:
        if (state->call.state == CALL_STATE_IDLE) {
            app_call_start(state, false);
        } else {
            app_call_toggle_mute(state);
        }
        break;
    default: return false;
    }
    return true;
}

bool app_click_huddle(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_HUDDLE_TOGGLE:         app_huddle_toggle_current(state); break;
    case UI_HIT_HUDDLE_MUTE:           app_huddle_toggle_mute(state); break;
    case UI_HIT_HUDDLE_VIDEO:          app_huddle_toggle_video(state); break;
    case UI_HIT_HUDDLE_SCREEN:         app_huddle_toggle_screen_share(state); break;
    case UI_HIT_HUDDLE_RECORD:         app_huddle_toggle_recording(state); break;
    case UI_HIT_HUDDLE_BLUR:           app_huddle_toggle_blur(state); break;
    case UI_HIT_HUDDLE_CAPTIONS:       app_huddle_toggle_captions(state); break;
    case UI_HIT_CAPTIONS_MODEL:        app_media_pick_captions_model(state); break;
    case UI_HIT_HUDDLE_THREAD:         app_huddle_open_thread(state); break;
    case UI_HIT_HUDDLE_LEAVE:          app_huddle_leave(state); break;
    default: return false;
    }
    return true;
}

bool app_click_productivity(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_PINS_OPEN:          app_prod_toggle_pins_panel(state); break;
    case UI_HIT_PINS_CLOSE:
        if (state->prod.is_pins_open) {
            app_prod_toggle_pins_panel(state);
        }
        break;
    case UI_HIT_PIN_JUMP:           app_prod_pin_jump(state, hit->index); break;
    case UI_HIT_PIN_UNPIN:          app_prod_pin_unpin(state, hit->index); break;
    case UI_HIT_LATER_VIEW:         app_prod_open_later_view(state); break;
    case UI_HIT_SCHEDULED_VIEW:     app_prod_open_scheduled_view(state); break;
    case UI_HIT_LATER_TAB:
        if (hit->index <= (uint32_t)BOOKMARK_ARCHIVED) {
            app_prod_set_later_tab(state, (BookmarkStatus)hit->index);
        }
        break;
    case UI_HIT_BOOKMARK_JUMP:      app_prod_bookmark_jump(state, hit->index); break;
    case UI_HIT_BOOKMARK_STATUS:
        app_prod_bookmark_set_status(state, hit->index / 4u, (BookmarkStatus)(hit->index % 4u));
        break;
    case UI_HIT_BOOKMARK_REMOVE:    app_prod_bookmark_remove(state, hit->index); break;
    case UI_HIT_REMINDER_SNOOZE:    app_prod_reminder_snooze(state, hit->index); break;
    case UI_HIT_REMINDER_COMPLETE:  app_prod_reminder_complete(state, hit->index); break;
    case UI_HIT_REMINDER_RESTORE:   app_prod_reminder_restore(state, hit->index); break;
    case UI_HIT_REMINDER_REMOVE:    app_prod_reminder_remove(state, hit->index); break;
    case UI_HIT_REMINDER_JUMP:      app_prod_reminder_jump(state); break;
    case UI_HIT_SCHEDULED_EDIT:     app_prod_scheduled_edit(state, hit->index); break;
    case UI_HIT_SCHEDULED_SEND_NOW: app_prod_scheduled_send_now(state, hit->index); break;
    case UI_HIT_SCHEDULED_CANCEL:   app_prod_scheduled_cancel(state, hit->index); break;
    case UI_HIT_REMIND_PRESET:      app_prod_remind_preset(state, hit->index); break;
    case UI_HIT_FORWARD_TARGET:     app_prod_forward_to_channel(state, hit->index); break;
    case UI_HIT_SNIPPET_LANG_PREV:  app_prod_snippet_cycle_lang(state, -1); break;
    case UI_HIT_SNIPPET_LANG_NEXT:  app_prod_snippet_cycle_lang(state, 1); break;
    default: return false;
    }
    return true;
}
