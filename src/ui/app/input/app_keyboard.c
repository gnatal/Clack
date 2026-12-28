#include "ui/app/input/app_input_internal.h"

static void app_viewer_handle_key(AppState *state, SDL_Keycode key) {
    switch (key) {
    case SDLK_ESCAPE: app_media_close_viewer(state); break;
    case SDLK_SPACE:  app_media_viewer_toggle_play(state); break;
    case SDLK_F:      app_media_viewer_toggle_fullscreen(state); break;
    case SDLK_LEFT:   app_media_viewer_seek_by(state, -5000); break;
    case SDLK_RIGHT:  app_media_viewer_seek_by(state, 5000); break;
    default:          break;
    }
}

static void app_step_channel(AppState *state, int32_t step) {
    int32_t count = (int32_t)state->dir.channel_count;
    if (count == 0) {
        return;
    }
    int32_t index = dir_channel_index(&state->dir, state->active_channel_id);
    int32_t next = (index < 0) ? 0 : (index + step + count) % count;
    app_switch_channel(state, state->dir.channels[next].id);
}

static bool app_handle_channel_step(AppState *state, const SDL_KeyboardEvent *key) {
    bool is_alt = (key->mod & SDL_KMOD_ALT) != 0;
    bool is_arrow = key->key == SDLK_UP || key->key == SDLK_DOWN;
    if (!is_alt || !is_arrow || state->modal != MODAL_NONE) {
        return false;
    }
    if ((key->mod & SDL_KMOD_SHIFT) != 0) {
        app_prod_cycle_unread(state, key->key == SDLK_DOWN);
    } else {
        app_step_channel(state, (key->key == SDLK_UP) ? -1 : 1);
    }
    return true;
}

static bool app_handle_popup_key(AppState *state, SDL_Keycode key) {
    if (state->modal == MODAL_NONE &&
        (app_command_handle_key(state, key) || app_mention_handle_key(state, key) || app_emoji_handle_key(state, key))) {
        return true;
    }
    if (key == SDLK_ESCAPE && app_sidebar_drag_is_armed(state)) {
        app_sidebar_drag_cancel(state);
        return true;
    }
    if (key == SDLK_ESCAPE && state->is_picker_open) {
        app_emoji_close_picker(state);
        return true;
    }
    if (key == SDLK_ESCAPE && state->selection.is_active && state->modal == MODAL_NONE) {
        selection_clear(&state->selection);
        state->needs_redraw = true;
        return true;
    }
    if (state->modal == MODAL_SEARCH) {
        return app_search_handle_key(state, key);
    }
    return state->modal == MODAL_QUICK_SWITCHER && app_quick_switcher_handle_key(state, key);
}

static void app_handle_enter(AppState *state) {
    if (state->modal != MODAL_NONE) {
        app_modal_submit(state);
    } else if (state->thread.is_open && state->thread.has_focus) {
        app_send_thread_input(state);
    } else {
        app_send_input(state);
    }
    state->needs_redraw = true;
}

static bool app_handle_newline(AppState *state, InputEdit *input, SDL_Keycode key, bool is_shift) {
    bool is_enter = key == SDLK_RETURN || key == SDLK_KP_ENTER;
    bool is_dialog_text = state->modal == MODAL_CHANNELS;
    bool is_composer_text = state->modal == MODAL_NONE && is_shift;
    if (!is_enter || !input->multiline || (!is_dialog_text && !is_composer_text)) {
        return false;
    }
    if (input_edit_insert_newline(input)) {
        state->needs_redraw = true;
        if (is_composer_text) {
            app_draft_save_active(state);
        }
    }
    return true;
}

static bool app_handle_shift_key(InputEdit *input, SDL_Keycode key, bool *needs_redraw) {
    bool changed = false;
    switch (key) {
    case SDLK_LEFT:  changed = input_edit_select_left(input); break;
    case SDLK_RIGHT: changed = input_edit_select_right(input); break;
    case SDLK_UP:    changed = input_edit_select_up(input); break;
    case SDLK_DOWN:  changed = input_edit_select_down(input); break;
    case SDLK_HOME:  changed = input_edit_select_home(input); break;
    case SDLK_END:   changed = input_edit_select_end(input); break;
    default:         return false;
    }
    *needs_redraw |= changed;
    return true;
}

static bool app_handle_escape(AppState *state, InputEdit *input) {
    if (state->modal != MODAL_NONE) {
        app_modal_close(state);
    } else if (state->notify.is_user_menu_open) {
        state->notify.is_user_menu_open = false;
        state->needs_redraw = true;
    } else if (state->editing_message_id != 0) {
        app_edit_cancel(state);
    } else if (state->notify.is_profile_open) {
        app_profile_close(state);
    } else if (state->thread.is_open && state->thread.has_focus) {
        app_thread_close(state);
    } else {
        return input_edit_select_range(input, input->cursor, input->cursor);
    }
    return false;
}

static bool app_handle_up(AppState *state, InputEdit *input) {
    bool is_empty_composer = state->modal == MODAL_NONE && !state->thread.has_focus &&
                             state->editing_message_id == 0 && state->input.len == 0;
    if (is_empty_composer) {
        app_edit_begin_last_own(state);
        return false;
    }
    return input_edit_move_up(input);
}

static void app_handle_edit_key(AppState *state, InputEdit *input, SDL_Keycode key) {
    bool changed = false;
    switch (key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:  app_handle_enter(state); break;
    case SDLK_ESCAPE:    changed = app_handle_escape(state, input); break;
    case SDLK_BACKSPACE: changed = input_edit_backspace(input); break;
    case SDLK_DELETE:    changed = input_edit_delete(input); break;
    case SDLK_LEFT:      changed = input_edit_move_left(input); break;
    case SDLK_RIGHT:     changed = input_edit_move_right(input); break;
    case SDLK_UP:        changed = app_handle_up(state, input); break;
    case SDLK_DOWN:      changed = input_edit_move_down(input); break;
    case SDLK_HOME:      changed = input_edit_move_home(input); break;
    case SDLK_END:       changed = input_edit_move_end(input); break;
    default:             break;
    }
    bool is_text_edit = changed && (key == SDLK_BACKSPACE || key == SDLK_DELETE);
    if (is_text_edit && state->modal == MODAL_NONE) {
        app_draft_save_active(state);
        app_prod_on_composer_edit(state);
    }
    state->needs_redraw |= changed;
}

void app_handle_key(AppState *state, const SDL_KeyboardEvent *key) {
    if (state->viewer.is_open) {
        app_viewer_handle_key(state, key->key);
        return;
    }
    bool is_primary_mod = (key->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    bool is_shift = (key->mod & SDL_KMOD_SHIFT) != 0;
    if (is_primary_mod && app_handle_shortcut(state, key->key, key->mod)) {
        return;
    }
    if (app_handle_channel_step(state, key) || app_handle_popup_key(state, key->key)) {
        return;
    }
    if (key->key == SDLK_TAB && state->modal != MODAL_NONE) {
        app_modal_cycle_focus(state, is_shift);
        return;
    }
    InputEdit *input = app_focused_input(state);
    if (app_handle_newline(state, input, key->key, is_shift)) {
        return;
    }
    if (is_shift && app_handle_shift_key(input, key->key, &state->needs_redraw)) {
        return;
    }
    app_handle_edit_key(state, input, key->key);
}
