// Keyboard, clipboard and click handling. Part of the wiring layer: turns
// user actions into NetCommands and AppState changes.

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "ui/app.h"

static void app_modal_open(AppState *state, ModalKind kind) {
    if (kind == MODAL_INVITE && app_active_channel(state) == NULL) {
        return;
    }
    app_emoji_close_picker(state);
    state->modal = kind;
    state->modal_error[0] = '\0';
    input_edit_clear(&state->modal_input);
    state->needs_redraw = true;
}

static void app_modal_close(AppState *state) {
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
    input_edit_clear(&state->modal_input);
    state->needs_redraw = true;
}

// The field the keyboard currently edits.
static InputEdit *app_focused_input(AppState *state) {
    return (state->modal != MODAL_NONE) ? &state->modal_input : &state->input;
}

static void app_send_input(AppState *state) {
    StrSlice text = input_edit_trimmed(&state->input);
    const DirChannel *channel = app_active_channel(state);
    if (text.len == 0 || channel == NULL) {
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_notice(state, "Not connected: your message was kept in the input box.");
        return;
    }
    // Not shown locally until the hub echoes it back with its id: the hub's
    // order is the only order, so every client sees the same feed.
    NetCommand cmd = {0};
    ErrCode err = net_command_make_send_text(channel->id, text, &cmd);
    if (err == ERR_OK) {
        err = transport_send(state->transport, &cmd);
    }
    if (err != ERR_OK) {
        net_command_release(&cmd);
        app_notice(state, "Could not send message (%s).", err_str(err));
        return;
    }
    input_edit_clear(&state->input);
    state->autocomplete_dismissed_at = SIZE_MAX;
    state->autocomplete_index = 0;
    state->should_scroll_to_bottom = true;
}

// Typed names are normalised before validation: "#My Team" -> "my-team",
// "@Alice" -> "Alice". The result is written into out (cap > 32 bytes).
static size_t app_normalize_name(StrSlice in, bool is_channel, char *out, size_t cap) {
    size_t start = 0;
    if (in.len > 0 && (in.ptr[0] == '#' || in.ptr[0] == '@')) {
        start = 1;
    }
    size_t len = 0;
    for (size_t i = start; i < in.len && len + 1 < cap; i++) {
        char c = in.ptr[i];
        if (is_channel && c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        if (is_channel && c == ' ') {
            c = '-';
        }
        out[len] = c;
        len++;
    }
    out[len] = '\0';
    return len;
}

static void app_submit_create_channel(AppState *state, StrSlice name) {
    if (!proto_channel_name_is_valid(name)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Use 1-32 lowercase letters, digits, '-' or '_'.");
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Not connected to the server.");
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_CREATE_CHANNEL;
    memcpy(cmd.data.create_channel.name, name.ptr, name.len);
    if (transport_send(state->transport, &cmd) != ERR_OK) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Could not reach the network thread.");
        return;
    }
    // Switch to it as soon as the hub announces it.
    memcpy(state->pending_channel, name.ptr, name.len);
    state->pending_channel[name.len] = '\0';
    app_modal_close(state);
}

static void app_submit_invite(AppState *state, StrSlice name) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        app_modal_close(state);
        return;
    }
    if (!proto_user_name_is_valid(name)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "User names are 1-32 letters, digits, '.', '_' or '-'.");
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Not connected to the server.");
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_INVITE;
    cmd.data.invite.channel_id = channel->id;
    memcpy(cmd.data.invite.user_name, name.ptr, name.len);
    if (transport_send(state->transport, &cmd) != ERR_OK) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Could not reach the network thread.");
        return;
    }
    app_notice(state, "Invited %.*s to #%s.", (int)name.len, name.ptr, channel->name);
    app_modal_close(state);
}

static void app_modal_submit(AppState *state) {
    char name[PROTO_MAX_NAME_BYTES + 2];  // One spare byte detects "too long".
    if (state->modal == MODAL_ADD_EMOTE) {
        // Emote names are case-sensitive shortcodes: validated as typed.
        app_emoji_submit_emote_name(state, input_edit_trimmed(&state->modal_input));
        state->needs_redraw = true;
        return;
    }
    bool is_channel = state->modal == MODAL_CREATE_CHANNEL;
    size_t len = app_normalize_name(input_edit_trimmed(&state->modal_input), is_channel, name,
                                    sizeof(name));
    StrSlice slice = str_make(name, len);
    switch (state->modal) {
    case MODAL_CREATE_CHANNEL: app_submit_create_channel(state, slice); break;
    case MODAL_INVITE:         app_submit_invite(state, slice); break;
    case MODAL_ADD_EMOTE:
    case MODAL_NONE:           break;
    }
    state->needs_redraw = true;
}

static void app_paste(AppState *state) {
    char *clip = SDL_GetClipboardText();
    if (clip != NULL) {
        // input_edit_insert validates UTF-8 and strips control characters.
        InputEdit *input = app_focused_input(state);
        state->needs_redraw |= input_edit_insert(input, str_from_cstr(clip));
        SDL_free(clip);
    }
}

// Without a selection model, copy/cut act on the whole field.
static void app_copy(AppState *state, bool should_cut) {
    InputEdit *input = app_focused_input(state);
    if (input->len == 0) {
        return;
    }
    SDL_SetClipboardText(input->text);  // Always NUL-terminated.
    if (should_cut) {
        input_edit_clear(input);
        state->needs_redraw = true;
    }
}

// Alt+Up / Alt+Down: previous / next channel in sidebar order.
static void app_step_channel(AppState *state, int32_t step) {
    int32_t count = (int32_t)state->dir.channel_count;
    if (count == 0) {
        return;
    }
    int32_t index = dir_channel_index(&state->dir, state->active_channel_id);
    int32_t next = (index < 0) ? 0 : (index + step + count) % count;
    app_switch_channel(state, state->dir.channels[next].id);
}

static bool app_handle_shortcut(AppState *state, SDL_Keycode key) {
    switch (key) {
    case SDLK_V: app_paste(state); return true;
    case SDLK_C: app_copy(state, false); return true;
    case SDLK_X: app_copy(state, true); return true;
    case SDLK_N: app_modal_open(state, MODAL_CREATE_CHANNEL); return true;
    case SDLK_I: app_modal_open(state, MODAL_INVITE); return true;
    case SDLK_O: app_media_pick_file(state); return true;
    case SDLK_E: app_emoji_open_picker(state, 0); return true;
    default:     return false;
    }
}

static void app_handle_enter(AppState *state) {
    if (state->modal != MODAL_NONE) {
        app_modal_submit(state);
    } else {
        app_send_input(state);
    }
    state->needs_redraw = true;
}

static void app_handle_key(AppState *state, const SDL_KeyboardEvent *key) {
    // Cmd on macOS, Ctrl elsewhere.
    bool is_primary_mod = (key->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    bool is_alt = (key->mod & SDL_KMOD_ALT) != 0;
    if (is_primary_mod && app_handle_shortcut(state, key->key)) {
        return;
    }
    if (is_alt && state->modal == MODAL_NONE && (key->key == SDLK_UP || key->key == SDLK_DOWN)) {
        app_step_channel(state, (key->key == SDLK_UP) ? -1 : 1);
        return;
    }
    if (state->modal == MODAL_NONE && app_emoji_handle_key(state, key->key)) {
        return;  // The autocomplete popup took it.
    }
    if (key->key == SDLK_ESCAPE && state->is_picker_open) {
        app_emoji_close_picker(state);
        return;
    }
    InputEdit *input = app_focused_input(state);
    bool changed = false;
    switch (key->key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:  app_handle_enter(state); break;
    case SDLK_ESCAPE:
        if (state->modal != MODAL_NONE) {
            app_modal_close(state);
        }
        break;
    case SDLK_BACKSPACE: changed = input_edit_backspace(input); break;
    case SDLK_DELETE:    changed = input_edit_delete(input); break;
    case SDLK_LEFT:      changed = input_edit_move_left(input); break;
    case SDLK_RIGHT:     changed = input_edit_move_right(input); break;
    case SDLK_HOME:      changed = input_edit_move_home(input); break;
    case SDLK_END:       changed = input_edit_move_end(input); break;
    default:             break;
    }
    state->needs_redraw |= changed;
}

void app_handle_sdl_event(AppState *state, const SDL_Event *event) {
    switch (event->type) {
    case SDL_EVENT_QUIT:
        state->should_quit = true;
        break;
    case SDL_EVENT_TEXT_INPUT:
        state->needs_redraw |= input_edit_insert(app_focused_input(state),
                                                 str_from_cstr(event->text.text));
        break;
    case SDL_EVENT_KEY_DOWN:
        app_handle_key(state, &event->key);
        break;
    case SDL_EVENT_DROP_FILE:
        // The path the user dropped is only ever read; the upload is named
        // by its digest, and its display name is sanitised by the worker.
        app_media_attach_path(state, event->drop.data);
        break;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_EXPOSED:
        state->needs_redraw = true;
        break;
    default:
        if (event->type == state->media_event_type) {
            app_media_on_user_event(state, event);
        }
        break;
    }
}

static bool app_hit_is_picker(UiHitKind kind) {
    return kind == UI_HIT_EMOJI_BUTTON || kind == UI_HIT_PICKER_PANEL || kind == UI_HIT_PICKER_TAB ||
           kind == UI_HIT_PICKER_ITEM || kind == UI_HIT_PICKER_ADD_EMOTE || kind == UI_HIT_ADD_REACTION;
}

static void app_click_add_reaction(AppState *state, uint32_t row) {
    if (row < state->window.count) {
        app_emoji_open_picker(state, state->window.items[row].id);
    }
}

void app_handle_click(AppState *state, const UiHit *hit) {
    if (state->is_picker_open && !app_hit_is_picker(hit->kind)) {
        app_emoji_close_picker(state);  // A click anywhere else dismisses it.
    }
    switch (hit->kind) {
    case UI_HIT_CHANNEL:
        if (hit->index < state->dir.channel_count) {
            app_switch_channel(state, state->dir.channels[hit->index].id);
        }
        break;
    case UI_HIT_NEW_CHANNEL:    app_modal_open(state, MODAL_CREATE_CHANNEL); break;
    case UI_HIT_INVITE:         app_modal_open(state, MODAL_INVITE); break;
    case UI_HIT_MODAL_SUBMIT:   app_modal_submit(state); break;
    case UI_HIT_MODAL_CANCEL:
    case UI_HIT_MODAL_BACKDROP: app_modal_close(state); break;
    case UI_HIT_MODAL_PANEL:    break;
    case UI_HIT_ATTACH:         app_media_pick_file(state); break;
    case UI_HIT_MEDIA_PLAY:     app_media_toggle_play(state, hit->index); break;
    case UI_HIT_MEDIA_SCRUB:    app_media_scrub(state, hit->index, hit->fraction); break;
    case UI_HIT_MEDIA_SAVE:     app_media_save(state, hit->index); break;
    case UI_HIT_EMOJI_BUTTON:   app_emoji_open_picker(state, 0); break;
    case UI_HIT_PICKER_PANEL:   break;
    case UI_HIT_PICKER_TAB:     app_emoji_set_picker_category(state, hit->index); break;
    case UI_HIT_PICKER_ITEM:    app_emoji_pick_item(state, hit->index); break;
    case UI_HIT_PICKER_ADD_EMOTE:
        app_modal_open(state, MODAL_ADD_EMOTE);
        break;
    case UI_HIT_REACTION:
        app_emoji_toggle_reaction(state, hit->index / UI_HIT_REACTION_STRIDE, hit->index % UI_HIT_REACTION_STRIDE);
        break;
    case UI_HIT_ADD_REACTION:   app_click_add_reaction(state, hit->index); break;
    case UI_HIT_AUTOCOMPLETE:   app_emoji_accept_suggestion(state, hit->index); break;
    case UI_HIT_NONE:           break;
    }
    state->needs_redraw = true;
}
