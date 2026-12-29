#include "ui/app/input/app_input_internal.h"
#include "ui/components/chat/key_change_notice.h"

bool app_click_composer(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_FORMAT_TOGGLE:
        state->thread.has_focus = false;
        state->show_format_toolbar = !state->show_format_toolbar;
        break;
    case UI_HIT_FORMAT_APPLY:
        if (hit->index < (uint32_t)INPUT_FMT_COUNT && state->modal == MODAL_NONE) {
            state->thread.has_focus = false;
            if (input_edit_apply_format(&state->input, (InputFormatKind)hit->index)) {
                app_draft_save_active(state);
            }
        }
        break;
    case UI_HIT_INPUT_SEND:
        state->thread.has_focus = false;
        app_send_input(state);
        break;
    case UI_HIT_MENTION_INSERT:
        state->thread.has_focus = false;
        if (state->modal == MODAL_NONE && input_edit_insert(&state->input, str_from_cstr("@"))) {
            app_draft_save_active(state);
        }
        break;
    case UI_HIT_INPUT_CODE:
        if (state->modal == MODAL_NONE) {
            state->thread.has_focus = false;
            if (input_edit_apply_format(&state->input, INPUT_FMT_CODE_BLOCK)) {
                app_draft_save_active(state);
            }
        }
        break;
    case UI_HIT_STAGE_REMOVE:
        app_media_remove_staged(state, false, hit->index);
        break;
    case UI_HIT_EDIT_CANCEL:
        app_edit_cancel(state);
        break;
    case UI_HIT_COMPOSER_FIELD:
        state->thread.has_focus = false;
        break;
    case UI_HIT_ATTACH:
        state->thread.has_focus = false;
        app_media_pick_file_in(state, false);
        break;
    case UI_HIT_EMOJI_BUTTON:
        state->thread.has_focus = false;
        app_emoji_open_picker_in(state, 0, false);
        break;
    case UI_HIT_AUTOCOMPLETE:      app_emoji_accept_suggestion(state, hit->index); break;
    case UI_HIT_SEND_LATER_MENU:   app_prod_toggle_send_later_menu(state); break;
    case UI_HIT_SEND_LATER_PRESET: app_prod_schedule_preset(state, hit->index); break;
    case UI_HIT_SNIPPET_OPEN:      app_prod_open_snippet_modal(state); break;
    case UI_HIT_KEY_NOTICE_DISMISS:
        app_group_dismiss_key_notice(state, (hit->index == (uint32_t)KEY_NOTICE_IN_THREAD)
                                                ? state->thread.channel_id : state->active_channel_id);
        break;
    case UI_HIT_CACHE_NOTICE_DISMISS:
        state->is_cache_replaced_notice_shown = false;
        break;
    case UI_HIT_STAGE_ERROR_DISMISS:
        app_media_dismiss_stage_error(state, hit->index != 0);
        break;
    default: return false;
    }
    return true;
}

bool app_click_picker(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_PICKER_PANEL: break;
    case UI_HIT_PICKER_TAB:   app_emoji_set_picker_category(state, hit->index); break;
    case UI_HIT_PICKER_ITEM:  app_emoji_pick_item(state, hit->index); break;
    case UI_HIT_PICKER_ADD_EMOTE:
        app_modal_open(state, MODAL_ADD_EMOTE);
        break;
    default: return false;
    }
    return true;
}

static void app_click_add_reaction(AppState *state, uint32_t row) {
    if (row < state->window.count) {
        app_emoji_open_picker(state, state->window.items[row].id);
    }
}

bool app_click_message(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_MSG_REPLY:
        if (hit->index < state->window.count) {
            const ChatMessage *m = &state->window.items[hit->index];
            uint64_t root = (m->parent_id != 0) ? m->parent_id : m->id;
            app_thread_open(state, state->active_channel_id, root);
        }
        break;
    case UI_HIT_MSG_EDIT:
        if (hit->index < state->window.count) {
            app_edit_begin(state, state->window.items[hit->index].id);
        }
        break;
    case UI_HIT_MSG_DELETE:
        if (hit->index < state->window.count) {
            app_delete_message(state, state->window.items[hit->index].id);
        }
        break;
    case UI_HIT_MSG_PIN:           app_prod_toggle_pin(state, hit->index); break;
    case UI_HIT_MSG_MARK_UNREAD:   app_prod_mark_unread(state, hit->index); break;
    case UI_HIT_MSG_COPY_LINK:     app_prod_copy_link(state, hit->index); break;
    case UI_HIT_MSG_SAVE_LATER:    app_prod_save_later(state, hit->index); break;
    case UI_HIT_MSG_REMIND:        app_prod_open_remind_modal(state, hit->index); break;
    case UI_HIT_MSG_FORWARD:       app_prod_open_forward_modal(state, hit->index); break;
    case UI_HIT_MSG_QUOTE:         app_prod_quote_message(state, hit->index); break;
    case UI_HIT_MSG_TRANSLATE:     app_prod_translate_message(state, hit->index); break;
    case UI_HIT_MSG_MORE:          app_prod_toggle_msg_menu(state, hit->index); break;
    case UI_HIT_MSG_REPORT:
        if (state->prod.b != NULL) {
            state->prod.b->msg_menu_message_id = 0;
        }
        app_report_open(state, hit->index);
        break;
    case UI_HIT_REACTION:
        app_emoji_toggle_reaction(state, hit->index / UI_HIT_REACTION_STRIDE, hit->index % UI_HIT_REACTION_STRIDE);
        break;
    case UI_HIT_ADD_REACTION:      app_click_add_reaction(state, hit->index); break;
    case UI_HIT_APPS_ACTION:       app_apps_on_action(state, hit->index); break;
    case UI_HIT_TRANSLATE_DISMISS: app_prod_translate_dismiss(state, hit->index); break;
    default: return false;
    }
    return true;
}

static void app_click_open_media(AppState *state, uint32_t row) {
    const Attachment *att = (row < state->window.count)
                                ? mw_msg_attachment(&state->window, &state->window.items[row])
                                : NULL;
    bool is_image = att != NULL && att->kind == ATTACH_KIND_IMAGE;
    if (is_image) {
        app_media_open_viewer(state, row);
    } else {
        app_media_toggle_play(state, row);
    }
}

bool app_click_media(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_MEDIA_PLAY:        app_click_open_media(state, hit->index); break;
    case UI_HIT_MEDIA_EXPAND:      app_media_open_viewer(state, hit->index); break;
    case UI_HIT_MEDIA_SCRUB:       app_media_scrub(state, hit->index, hit->fraction); break;
    case UI_HIT_MEDIA_SAVE:        app_media_save(state, hit->index); break;
    case UI_HIT_SNIPPET_TOGGLE:    app_prod_snippet_toggle_expand(state, hit->index); break;
    case UI_HIT_SNIPPET_COPY:      app_prod_snippet_copy(state, hit->index); break;
    case UI_HIT_SNIPPET_SAVE:      app_media_save(state, hit->index); break;
    case UI_HIT_VIEWER_BACKDROP:
    case UI_HIT_VIEWER_CLOSE:      app_media_close_viewer(state); break;
    case UI_HIT_VIEWER_PANEL:      break;
    case UI_HIT_VIEWER_PICTURE:
    case UI_HIT_VIEWER_PLAY:       app_media_viewer_toggle_play(state); break;
    case UI_HIT_VIEWER_SCRUB:      app_media_viewer_scrub(state, hit->fraction); break;
    case UI_HIT_VIEWER_FULLSCREEN: app_media_viewer_toggle_fullscreen(state); break;
    case UI_HIT_VIEWER_SAVE:       app_media_viewer_save(state); break;
    default: return false;
    }
    return true;
}

static void app_click_open_thread_media(AppState *state, uint32_t index) {
    if (!state->thread.is_open) {
        return;
    }
    bool is_image = false;
    if (index == APP_THREAD_ROOT_MEDIA_INDEX) {
        is_image = state->thread.root_has_attachment &&
                   state->thread.root_attachment.kind == ATTACH_KIND_IMAGE;
    } else if (index < state->thread.window.count) {
        const Attachment *att = mw_msg_attachment(&state->thread.window, &state->thread.window.items[index]);
        is_image = att != NULL && att->kind == ATTACH_KIND_IMAGE;
    }
    if (is_image) {
        app_media_thread_open_viewer(state, index);
    } else {
        app_media_thread_toggle_play(state, index);
    }
}

bool app_click_thread(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_THREAD_CLOSE:
        app_thread_close(state);
        break;
    case UI_HIT_THREAD_BROADCAST_TOGGLE:
        if (state->thread.is_open) {
            state->thread.broadcast_to_channel = !state->thread.broadcast_to_channel;
        }
        break;
    case UI_HIT_THREAD_REACTION:
        app_emoji_toggle_thread_reaction(state, hit->index / UI_HIT_REACTION_STRIDE,
                                         hit->index % UI_HIT_REACTION_STRIDE);
        break;
    case UI_HIT_THREAD_ADD_REACTION:
        if (state->thread.is_open && hit->index < state->thread.window.count) {
            app_emoji_open_picker_in(state, state->thread.window.items[hit->index].id, true);
        }
        break;
    case UI_HIT_THREAD_MEDIA_PLAY:
        app_click_open_thread_media(state, hit->index);
        break;
    case UI_HIT_THREAD_MEDIA_SCRUB:
        app_media_thread_scrub(state, hit->index, hit->fraction);
        break;
    case UI_HIT_THREAD_MEDIA_SAVE:
        app_media_thread_save(state, hit->index);
        break;
    case UI_HIT_THREAD_MEDIA_EXPAND:
        app_media_thread_open_viewer(state, hit->index);
        break;
    case UI_HIT_THREADS_VIEW:
        app_threads_view_open(state);
        break;
    case UI_HIT_THREADS_ITEM:
        if (hit->index < state->threads_view.count) {
            const AppThreadSummary *sum = &state->threads_view.items[hit->index];
            app_thread_open(state, sum->channel_id, sum->message_id);
        }
        break;
    default: return false;
    }
    return true;
}

bool app_click_thread_composer(AppState *state, const UiHit *hit) {
    switch (hit->kind) {
    case UI_HIT_THREAD_FIELD:
        if (state->thread.is_open) {
            state->thread.has_focus = true;
        }
        break;
    case UI_HIT_THREAD_MENTION_INSERT:
        if (state->thread.is_open && state->modal == MODAL_NONE) {
            state->thread.has_focus = true;
            if (input_edit_insert(&state->thread.input, str_from_cstr("@"))) {
                app_draft_save_active(state);
            }
        }
        break;
    case UI_HIT_THREAD_EMOJI_BUTTON:
        if (state->thread.is_open) {
            state->thread.has_focus = true;
            app_emoji_open_picker_in(state, 0, true);
        }
        break;
    case UI_HIT_THREAD_ATTACH:
        if (state->thread.is_open) {
            state->thread.has_focus = true;
            app_media_pick_file_in(state, true);
        }
        break;
    case UI_HIT_THREAD_FORMAT_TOGGLE:
        if (state->thread.is_open) {
            state->thread.has_focus = true;
            state->thread.show_format_toolbar = !state->thread.show_format_toolbar;
        }
        break;
    case UI_HIT_THREAD_FORMAT_APPLY:
        if (state->thread.is_open && hit->index < (uint32_t)INPUT_FMT_COUNT && state->modal == MODAL_NONE) {
            state->thread.has_focus = true;
            if (input_edit_apply_format(&state->thread.input, (InputFormatKind)hit->index)) {
                app_draft_save_active(state);
            }
        }
        break;
    case UI_HIT_THREAD_SEND:
        if (state->thread.is_open) {
            state->thread.has_focus = true;
            app_send_thread_input(state);
        }
        break;
    case UI_HIT_THREAD_STAGE_REMOVE:
        if (state->thread.is_open) {
            app_media_remove_staged(state, true, hit->index);
        }
        break;
    default: return false;
    }
    return true;
}
