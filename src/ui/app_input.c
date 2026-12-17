// Keyboard, clipboard and click handling. Part of the wiring layer: turns
// user actions into NetCommands and AppState changes.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "ui/app.h"
#include "ui/app_internal.h"
#include "ui/rich_view.h"

// ===========================================================================
// Dialog fields and focus
// ===========================================================================

uint32_t app_modal_field_count(const AppState *state) {
    switch (state->modal) {
    case MODAL_CREATE_CHANNEL:
    case MODAL_INVITE:
    case MODAL_NEW_DM:
    case MODAL_ADD_EMOTE:
    case MODAL_SEARCH:
    case MODAL_QUICK_SWITCHER:
    case MODAL_FILES_BROWSER:
    case MODAL_REMIND:
    case MODAL_SCHEDULE_CUSTOM:  return 1;
    case MODAL_CREATE_SNIPPET:
    case MODAL_TRANSLATE_NOTICE: return 2;
    case MODAL_STATUS:    return 2;  // Emoji, text.
    case MODAL_DEVICE_LINK:  // A recovery key, only while this device still needs its keys.
        return (state->sec.needs_link && state->sec.link_stage == LINK_STAGE_IDLE) ? 1u : 0u;
    case MODAL_SIGN_IN:   return app_auth_field_count(state);  // The welcome screen's form.
    case MODAL_PROFILE:   return app_settings_field_count(state);
    case MODAL_CHANNELS:  return app_channels_field_count(state);  // Part 16: per view.
    case MODAL_ADMIN:
    case MODAL_REPORT:    return app_admin_field_count(state);     // Part 21: per tab.
    case MODAL_CALL_DEVICES:
    case MODAL_MEMBERS:
    case MODAL_FORWARD:
    case MODAL_USER_CARD:
    case MODAL_CHANNEL_NOTIFY:
    case MODAL_SHORTCUTS:
    case MODAL_NONE:      return 0;
    }
    return 0;
}

uint32_t app_settings_field_count(const AppState *state) {
    switch (state->settings_tab) {
    case SETTINGS_TAB_PROFILE:       return (uint32_t)PROFILE_FIELD_CUSTOM + state->workspace.profile_field_count;
    case SETTINGS_TAB_NOTIFICATIONS: return (uint32_t)NOTIFY_FIELD_COUNT;
    case SETTINGS_TAB_SECURITY:      return (uint32_t)SECURITY_FIELD_COUNT;
    case SETTINGS_TAB_APPEARANCE:
    case SETTINGS_TAB_DISPLAY:
    case SETTINGS_TAB_DEVICES:
    case SETTINGS_TAB_ACCOUNT:
    case SETTINGS_TAB_ABOUT:
    case SETTINGS_TAB_COUNT:         return 0;
    }
    return 0;
}

bool app_modal_field_is_secret(const AppState *state, uint32_t field) {
    if (state->modal == MODAL_PROFILE && state->settings_tab == SETTINGS_TAB_SECURITY) {
        return field == SECURITY_FIELD_PASSWORD || field == SECURITY_FIELD_NEW_PASSWORD ||
               field == SECURITY_FIELD_CONFIRM;
    }
    if (state->modal != MODAL_SIGN_IN || field >= app_modal_field_count(state)) {
        return false;
    }
    switch (app_auth_field_kind(state, field)) {
    case AUTH_FIELD_PASSWORD:
    case AUTH_FIELD_CONFIRM:
    case AUTH_FIELD_NEW_PASSWORD: return true;
    case AUTH_FIELD_SERVER:
    case AUTH_FIELD_NAME:
    case AUTH_FIELD_RESET_CODE:
    case AUTH_FIELD_INVITE:
    case AUTH_FIELD_TOTP_CODE:    return false;  // One-time: seeing what was typed helps.
    }
    return false;
}

InputEdit *app_focused_input(AppState *state) {
    if (state->modal != MODAL_NONE) {
        return &state->modal_inputs[state->modal_focus % APP_MODAL_MAX_FIELDS];
    }
    if (state->thread.is_open && state->thread.has_focus) {
        return &state->thread.input;
    }
    return &state->input;
}

const InputEdit *app_focused_input_const(const AppState *state) {
    if (state->modal != MODAL_NONE) {
        return &state->modal_inputs[state->modal_focus % APP_MODAL_MAX_FIELDS];
    }
    if (state->thread.is_open && state->thread.has_focus) {
        return &state->thread.input;
    }
    return &state->input;
}

uint32_t app_focus_field(const AppState *state) {
    // INPUT_FIELD_COMPOSER = 0, INPUT_FIELD_THREAD = 1, dialog field i = INPUT_FIELD_MODAL + i.
    if (state->modal != MODAL_NONE) {
        return 2u + state->modal_focus % APP_MODAL_MAX_FIELDS;
    }
    if (state->thread.is_open && state->thread.has_focus) {
        return 1u;
    }
    return 0u;
}

// Passwords typed into the sign-in dialog never outlive it.
static void app_modal_clear_fields(AppState *state) {
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        crypto_wipe(&state->modal_inputs[i], sizeof(state->modal_inputs[i]));
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_focus = 0;
}

void app_modal_open(AppState *state, ModalKind kind) {
    if ((kind == MODAL_INVITE || kind == MODAL_MEMBERS) && app_active_channel(state) == NULL) {
        return;
    }
    if (kind == MODAL_SEARCH && !state->has_account) {
        return;
    }
    if (state->modal == MODAL_SIGN_IN) {
        return;  // Nothing else works until the account is signed in.
    }
    app_emoji_close_picker(state);
    app_modal_clear_fields(state);
    state->modal = kind;
    state->modal_error[0] = '\0';
    state->add_emote_stage = ADD_EMOTE_NAMING;
    if (kind == MODAL_STATUS) {
        app_status_open(state);
    } else if (kind == MODAL_PROFILE && state->settings_tab == SETTINGS_TAB_NOTIFICATIONS) {
        app_settings_notify_fill(state);
    } else if (kind == MODAL_PROFILE) {
        app_profile_discard_edit(state);
        if (state->settings_tab == SETTINGS_TAB_PROFILE) {
            app_profile_open(state);  // Only this tab shows our profile in the fields.
        } else if (state->settings_tab == SETTINGS_TAB_DEVICES) {
            app_call_refresh_devices(state);
        }
    } else if (kind == MODAL_CALL_DEVICES) {
        app_call_refresh_devices(state);
    } else if (kind == MODAL_SEARCH) {
        app_search_open(state);
    } else if (kind == MODAL_QUICK_SWITCHER) {
        app_quick_switcher_open(state);
    }
    state->needs_redraw = true;
}

// Closing the emote dialog abandons an add in progress: a pending check is
// dropped, and an upload already sent may still complete (and be announced).
// The sign-in dialog cannot be dismissed: without it the app has no account.
void app_modal_close(AppState *state) {
    if (state->modal == MODAL_SIGN_IN) {
        // A workspace added with "+" that never signed in can be dropped
        // (main.c closes it); the first one cannot: the app needs an account.
        if (state->is_added_workspace && !state->has_account) {
            transport_stop(&state->transport);
            state->wants_close_workspace = true;
        }
        return;
    }
    if (state->modal == MODAL_PROFILE) {
        app_profile_discard_edit(state);
    }
    if (state->modal == MODAL_CHANNELS) {
        app_channels_on_modal_close(state);  // Saves a canvas being edited.
    }
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
    state->add_emote_stage = ADD_EMOTE_NAMING;
    app_modal_clear_fields(state);
    state->needs_redraw = true;
}

static void app_modal_focus(AppState *state, uint32_t field) {
    uint32_t count = app_modal_field_count(state);
    if (count == 0 || field >= count || field == state->modal_focus) {
        return;
    }
    InputEdit *old = app_focused_input(state);
    input_edit_select_range(old, old->cursor, old->cursor);
    state->modal_focus = field;
    state->needs_redraw = true;
}

// Tab / Shift+Tab move between a dialog's fields.
static void app_modal_cycle_focus(AppState *state, bool is_backwards) {
    uint32_t count = app_modal_field_count(state);
    if (count < 2) {
        return;
    }
    uint32_t step = is_backwards ? count - 1u : 1u;
    app_modal_focus(state, (state->modal_focus + step) % count);
}

static int64_t app_input_wall_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t app_next_nonce(AppState *state) {
    state->next_client_nonce++;
    if (state->next_client_nonce == 0) {
        state->next_client_nonce = 1u;
    }
    return state->next_client_nonce;
}

static void app_send_input(AppState *state) {
    StrSlice text = input_edit_trimmed(&state->input);
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return;
    }
    if (app_active_is_archived(state)) {
        app_notice(state, "This channel is archived: it is read-only.");  // The draft stays.
        return;
    }
    if (state->editing_message_id == 0 && !app_may_post(state, channel, false)) {
        app_notice(state, "Only this channel's managers can post here.");  // Part 21; the draft stays.
        return;
    }
    app_prod_on_own_send(state);  // Part 14A: the next keystroke may announce typing again.
    if (state->editing_message_id == 0 && state->attachments.count > 0) {
        if (app_media_send_staged(state, channel, 0u, false, text, false)) {
            input_edit_clear(&state->input);
            app_draft_save_active(state);
            state->autocomplete_dismissed_at = SIZE_MAX;
            state->autocomplete_index = 0;
            state->should_scroll_to_bottom = true;
        }
        return;
    }
    if (text.len == 0) {
        return;
    }
    if (state->editing_message_id == 0 && app_prod_try_remind_command(state, text)) {
        state->autocomplete_dismissed_at = SIZE_MAX;
        state->autocomplete_index = 0;
        return;
    }
    uint64_t nonce = app_next_nonce(state);
    if (state->editing_message_id != 0) {
        uint64_t target_id = state->editing_message_id;
        if (state->conn_status != CONN_STATUS_ONLINE) {
            AppOutboxItem item = {0};
            item.client_nonce = nonce;
            item.channel_id = channel->id;
            item.target_message_id = target_id;
            item.msg_kind = (uint8_t)PROTO_MSG_EDIT;
            item.created_at_ms = app_input_wall_clock_ms();
            size_t n = (text.len <= PROTO_MAX_TEXT_BYTES) ? text.len : PROTO_MAX_TEXT_BYTES;
            memcpy(item.body, text.ptr, n);
            item.body[n] = '\0';
            item.body_len = n;
            app_outbox_enqueue_local(state, &item);
            app_edit_cancel(state);
            app_notice(state, "Offline: message edit queued and will send on reconnect.");
            return;
        }
        ErrCode err = (channel->dm_peer_id != 0)
                          ? app_e2ee_send_dm_action(state, channel, nonce, PROTO_MSG_EDIT, 0,
                                                    target_id, false, text)
                          : app_group_send_action(state, channel, nonce, PROTO_MSG_EDIT, 0,
                                                  target_id, false, text);
        if (err != ERR_OK) {
            app_notice(state, "Could not edit message (%s).", err_str(err));
            return;
        }
        state->editing_message_id = 0;
        state->editing_channel_id = 0;
        app_draft_restore_channel(state, channel->id);
        return;
    }

    if (state->conn_status != CONN_STATUS_ONLINE) {
        AppOutboxItem item = {0};
        item.client_nonce = nonce;
        item.channel_id = channel->id;
        item.msg_kind = (uint8_t)PROTO_MSG_POST;
        item.created_at_ms = app_input_wall_clock_ms();
        size_t n = (text.len <= PROTO_MAX_TEXT_BYTES) ? text.len : PROTO_MAX_TEXT_BYTES;
        memcpy(item.body, text.ptr, n);
        item.body[n] = '\0';
        item.body_len = n;
        app_outbox_enqueue_local(state, &item);
        input_edit_clear(&state->input);
        app_draft_save_active(state);
        state->autocomplete_dismissed_at = SIZE_MAX;
        state->autocomplete_index = 0;
        app_notice(state, "Offline: message queued and will send on reconnect.");
        return;
    }
    // Optimistic local send (Part 7). Everything is end-to-end encrypted
    // before it reaches the hub: direct messages pairwise (Part 9), #channels
    // with Sender Keys (Part 10). The hub only ever stores ciphertext.
    ErrCode err = (channel->dm_peer_id != 0) ? app_e2ee_send_dm_text(state, channel, nonce, text)
                                             : app_group_send_text(state, channel, nonce, text);
    if (err != ERR_OK) {
        if (channel->dm_peer_id == 0) {
            app_notice(state, "Could not send message (%s).", err_str(err));
        }
        return;
    }
    if (!state->window.has_newer) {
        static char display[PROTO_MAX_TEXT_BYTES];  // UI thread only.
        const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
        ChatMessageInput pending = {0};
        pending.author_id = state->self_user_id;
        pending.author = (self != NULL) ? str_from_cstr(self->name)
                                        : str_from_cstr(state->config.user_name);
        pending.body = app_display_text(text, display, sizeof(display));
        pending.sent_at_ms = app_input_wall_clock_ms();
        mw_insert_pending(&state->window, nonce, &pending);
    }
    input_edit_clear(&state->input);
    app_draft_save_active(state);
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

static void app_submit_new_dm(AppState *state, StrSlice name) {
    if (!proto_user_name_is_valid(name)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "User names are 1-32 letters, digits, '.', '_' or '-'.");
        return;
    }
    // Every user on the hub is in the directory (bootstrap sends them all).
    const DirUser *user = NULL;
    for (size_t i = 0; i < state->dir.user_count && user == NULL; i++) {
        if (str_equals(str_from_cstr(state->dir.users[i].name), name)) {
            user = &state->dir.users[i];
        }
    }
    if (user == NULL) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Nobody called @%.*s is on this server.",
                 (int)name.len, name.ptr);
        return;
    }
    uint64_t user_id = user->id;
    app_modal_close(state);
    app_open_dm(state, user_id);
}

// Enter on a search result opens it where it was said.
static void app_search_open_selected(AppState *state, uint32_t hit) {
    if (hit < state->search.hit_count) {
        app_search_activate(state, hit);
        app_modal_close(state);
    }
}

static void app_modal_submit(AppState *state) {
    char name[PROTO_MAX_NAME_BYTES + 2];  // One spare byte detects "too long".
    if (state->modal == MODAL_SEARCH) {
        app_search_open_selected(state, state->search.selected);
        return;
    }
    if (state->modal == MODAL_QUICK_SWITCHER) {
        app_quick_switcher_activate(state, state->quick_switcher.selected);
        return;
    }
    if (state->modal == MODAL_SHORTCUTS) {
        app_modal_close(state);
        return;
    }
    if (state->modal == MODAL_FILES_BROWSER) {
        app_search_open_selected(state, state->search.selected);
        return;
    }
    if (state->modal == MODAL_MEMBERS) {
        app_modal_close(state);
        return;
    }
    if (state->modal == MODAL_ADD_EMOTE) {
        // Emote names are case-sensitive shortcodes: validated as typed.
        app_emoji_submit_emote_name(state, input_edit_trimmed(&state->modal_inputs[0]));
        state->needs_redraw = true;
        return;
    }
    if (state->modal == MODAL_SIGN_IN || state->modal == MODAL_PROFILE) {
        if (state->modal == MODAL_SIGN_IN) {
            app_auth_submit(state);
        } else if (state->settings_tab == SETTINGS_TAB_PROFILE) {
            app_profile_submit(state);
        } else if (state->settings_tab == SETTINGS_TAB_NOTIFICATIONS) {
            app_settings_notify_submit(state);
        }
        state->needs_redraw = true;
        return;
    }
    if (state->modal == MODAL_STATUS) {
        app_status_submit(state);
        return;
    }
    if (state->modal == MODAL_CHANNELS) {
        app_channels_submit(state);
        state->needs_redraw = true;
        return;
    }
    if (state->modal == MODAL_ADMIN || state->modal == MODAL_REPORT) {
        app_admin_submit(state);  // Part 21.
        state->needs_redraw = true;
        return;
    }
    if (state->modal == MODAL_DEVICE_LINK) {
        app_sec_backup_restore(state, input_edit_trimmed(&state->modal_inputs[0]));
        crypto_wipe(&state->modal_inputs[0], sizeof(state->modal_inputs[0]));
        input_edit_clear(&state->modal_inputs[0]);
        state->needs_redraw = true;
        return;
    }
    bool is_channel = state->modal == MODAL_CREATE_CHANNEL;
    size_t len = app_normalize_name(input_edit_trimmed(&state->modal_inputs[0]), is_channel, name,
                                    sizeof(name));
    StrSlice slice = str_make(name, len);
    switch (state->modal) {
    case MODAL_CREATE_CHANNEL:   app_submit_create_channel(state, slice); break;
    case MODAL_INVITE:           app_submit_invite(state, slice); break;
    case MODAL_NEW_DM:           app_submit_new_dm(state, slice); break;
    case MODAL_REMIND:           app_prod_remind_submit_custom(state); break;
    case MODAL_SCHEDULE_CUSTOM:  app_prod_schedule_submit_custom(state); break;
    case MODAL_CREATE_SNIPPET:   app_prod_snippet_submit(state); break;
    case MODAL_TRANSLATE_NOTICE: app_prod_translate_notice_confirm(state); break;
    case MODAL_FORWARD:
    case MODAL_ADD_EMOTE:
    case MODAL_SIGN_IN:
    case MODAL_PROFILE:
    case MODAL_CALL_DEVICES:
    case MODAL_SEARCH:
    case MODAL_MEMBERS:
    case MODAL_STATUS:
    case MODAL_USER_CARD:
    case MODAL_DEVICE_LINK:
    case MODAL_CHANNEL_NOTIFY:
    case MODAL_CHANNELS:
    case MODAL_QUICK_SWITCHER:
    case MODAL_SHORTCUTS:
    case MODAL_FILES_BROWSER:
    case MODAL_ADMIN:
    case MODAL_REPORT:
    case MODAL_NONE:             break;
    }
    state->needs_redraw = true;
}

static void app_paste(AppState *state) {
    if (state->modal == MODAL_NONE && app_media_paste_clipboard(state)) {
        return;
    }
    char *clip = SDL_GetClipboardText();
    if (clip != NULL) {
        // input_edit_insert validates UTF-8 and preserves newlines in multi-line composers.
        InputEdit *input = app_focused_input(state);
        if (input_edit_insert(input, str_from_cstr(clip))) {
            state->needs_redraw = true;
            if (state->modal == MODAL_NONE) {
                app_draft_save_active(state);
            }
        }
        SDL_free(clip);
    }
}

// Text selected in the feed (read only, so cut just copies it). A press in
// the input field clears it, so at most one of the two selections is live.
static bool app_copy_feed_selection(AppState *state) {
    char *text = NULL;
    size_t len = 0;
    RichStyle style = rich_view_style(state, true);  // How message bodies are drawn.
    if (state->modal != MODAL_NONE || selection_is_empty(&state->selection) ||
        selection_copy_text(&state->selection, &state->window, &style, &text, &len) != ERR_OK) {
        return false;
    }
    if (!SDL_SetClipboardText(text)) {
        app_notice(state, "Could not copy to the clipboard.");
    }
    free(text);
    text = NULL;
    return true;
}

static void app_copy(AppState *state, bool should_cut) {
    if (app_copy_feed_selection(state)) {
        return;
    }
    InputEdit *input = app_focused_input(state);
    size_t start = 0;
    size_t end = 0;
    if (state->modal != MODAL_NONE && app_modal_field_is_secret(state, state->modal_focus)) {
        return;  // A masked password is never put on the clipboard.
    }
    if (!input_edit_selection(input, &start, &end)) {
        return;  // Nothing selected: nothing to copy.
    }
    char text[INPUT_EDIT_MAX_BYTES + 1];
    memcpy(text, &input->text[start], end - start);  // end <= len <= INPUT_EDIT_MAX_BYTES.
    text[end - start] = '\0';
    if (!SDL_SetClipboardText(text)) {
        app_notice(state, "Could not copy to the clipboard.");
        return;  // Never cut what was not copied.
    }
    if (should_cut) {
        state->needs_redraw |= input_edit_delete_selection(input);
    }
}

static void app_select_all(AppState *state) {
    selection_clear(&state->selection);
    input_edit_select_all(app_focused_input(state));
    state->needs_redraw = true;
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

static bool app_handle_shortcut(AppState *state, SDL_Keycode key, SDL_Keymod mod) {
    bool is_shift = (mod & SDL_KMOD_SHIFT) != 0;
    if (state->modal == MODAL_NONE) {
        InputEdit *focused = app_focused_input(state);
        if (key == SDLK_B && !is_shift) {
            state->needs_redraw |= input_edit_apply_format(focused, INPUT_FMT_BOLD);
            app_draft_save_active(state);
            return true;
        }
        if (key == SDLK_I && !is_shift) {
            state->needs_redraw |= input_edit_apply_format(focused, INPUT_FMT_ITALIC);
            app_draft_save_active(state);
            return true;
        }
        if (key == SDLK_X && is_shift) {
            state->needs_redraw |= input_edit_apply_format(focused, INPUT_FMT_STRIKE);
            app_draft_save_active(state);
            return true;
        }
        if (key == SDLK_C && is_shift) {
            state->needs_redraw |= input_edit_apply_format(focused, INPUT_FMT_CODE_BLOCK);
            app_draft_save_active(state);
            return true;
        }
        if (key == SDLK_K && is_shift) {
            state->needs_redraw |= input_edit_apply_format(focused, INPUT_FMT_LINK);
            app_draft_save_active(state);
            return true;
        }
    }
    switch (key) {
    case SDLK_V: app_paste(state); return true;
    case SDLK_C: app_copy(state, false); return true;
    case SDLK_X: app_copy(state, true); return true;
    case SDLK_A: app_select_all(state); return true;
    case SDLK_N: app_modal_open(state, MODAL_CREATE_CHANNEL); return true;
    case SDLK_K: app_modal_open(state, MODAL_QUICK_SWITCHER); return true;
    case SDLK_SLASH: app_modal_open(state, MODAL_SHORTCUTS); return true;
    case SDLK_LEFTBRACKET: app_nav_back(state); return true;
    case SDLK_RIGHTBRACKET: app_nav_forward(state); return true;
    case SDLK_I: app_modal_open(state, MODAL_INVITE); return true;
    case SDLK_O: app_media_pick_file_in(state, state->thread.is_open && state->thread.has_focus); return true;
    case SDLK_COMMA:
        state->settings_tab = SETTINGS_TAB_APPEARANCE;
        app_modal_open(state, MODAL_PROFILE);
        return true;
    case SDLK_EQUALS:
    case SDLK_PLUS:
    case SDLK_KP_PLUS:
        app_prefs_step_zoom(state, (int32_t)UI_ZOOM_STEP_PCT);
        return true;
    case SDLK_MINUS:
    case SDLK_KP_MINUS:
        app_prefs_step_zoom(state, -(int32_t)UI_ZOOM_STEP_PCT);
        return true;
    case SDLK_0:
    case SDLK_KP_0:
        app_prefs_set_zoom(state, UI_ZOOM_DEFAULT_PCT);
        return true;
    case SDLK_E:
        app_emoji_open_picker_in(state, 0, state->thread.is_open && state->thread.has_focus);
        return true;
    case SDLK_F: app_modal_open(state, MODAL_SEARCH); return true;  // Part 10: local search.
    default:     return false;
    }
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

// Shift + a cursor key extends the field's selection.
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

// While the media viewer is open it takes the keyboard: Esc closes it,
// Space plays or pauses, F toggles full screen, arrows seek a video.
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

static void app_handle_key(AppState *state, const SDL_KeyboardEvent *key) {
    if (state->viewer.is_open) {
        app_viewer_handle_key(state, key->key);
        return;
    }
    // Cmd on macOS, Ctrl elsewhere.
    bool is_primary_mod = (key->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    bool is_alt = (key->mod & SDL_KMOD_ALT) != 0;
    if (is_primary_mod && app_handle_shortcut(state, key->key, key->mod)) {
        return;
    }
    if (is_alt && state->modal == MODAL_NONE && (key->key == SDLK_UP || key->key == SDLK_DOWN)) {
        if ((key->mod & SDL_KMOD_SHIFT) != 0) {
            app_prod_cycle_unread(state, key->key == SDLK_DOWN);  // Part 14A: unread channels only.
        } else {
            app_step_channel(state, (key->key == SDLK_UP) ? -1 : 1);
        }
        return;
    }
    if (state->modal == MODAL_NONE && app_mention_handle_key(state, key->key)) {
        return;  // Part 15: the @/# suggestions took it.
    }
    if (state->modal == MODAL_NONE && app_emoji_handle_key(state, key->key)) {
        return;  // The autocomplete popup took it.
    }
    if (key->key == SDLK_ESCAPE && state->is_picker_open) {
        app_emoji_close_picker(state);
        return;
    }
    if (key->key == SDLK_ESCAPE && state->selection.is_active && state->modal == MODAL_NONE) {
        selection_clear(&state->selection);
        state->needs_redraw = true;
        return;
    }
    if (state->modal == MODAL_SEARCH && app_search_handle_key(state, key->key)) {
        return;
    }
    if (state->modal == MODAL_QUICK_SWITCHER && app_quick_switcher_handle_key(state, key->key)) {
        return;
    }
    if (key->key == SDLK_TAB && state->modal != MODAL_NONE) {
        app_modal_cycle_focus(state, (key->mod & SDL_KMOD_SHIFT) != 0);
        return;
    }
    InputEdit *input = app_focused_input(state);
    bool is_shift = (key->mod & SDL_KMOD_SHIFT) != 0;
    bool is_enter = key->key == SDLK_RETURN || key->key == SDLK_KP_ENTER;
    // Part 16: a multi-line dialog field (canvas, description) takes Enter
    // as a newline; its buttons save.
    bool is_modal_newline = is_enter && state->modal == MODAL_CHANNELS && input->multiline;
    if (is_modal_newline) {
        if (input_edit_insert_newline(input)) {
            state->needs_redraw = true;
        }
        return;
    }
    if (is_shift && is_enter && state->modal == MODAL_NONE && input->multiline) {
        if (input_edit_insert_newline(input)) {
            state->needs_redraw = true;
            app_draft_save_active(state);
        }
        return;
    }
    if (is_shift && app_handle_shift_key(input, key->key, &state->needs_redraw)) {
        return;
    }
    bool changed = false;
    bool text_edited = false;
    switch (key->key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:  app_handle_enter(state); break;
    case SDLK_ESCAPE:
        if (state->modal != MODAL_NONE) {
            app_modal_close(state);
        } else if (state->editing_message_id != 0) {
            app_edit_cancel(state);
        } else if (state->thread.is_open && state->thread.has_focus) {
            app_thread_close(state);
        } else {
            changed = input_edit_select_range(input, input->cursor, input->cursor);
        }
        break;
    case SDLK_BACKSPACE: changed = input_edit_backspace(input); text_edited = changed; break;
    case SDLK_DELETE:    changed = input_edit_delete(input); text_edited = changed; break;
    case SDLK_LEFT:      changed = input_edit_move_left(input); break;
    case SDLK_RIGHT:     changed = input_edit_move_right(input); break;
    case SDLK_UP:
        if (state->modal == MODAL_NONE && !state->thread.has_focus &&
            state->editing_message_id == 0 && state->input.len == 0) {
            app_edit_begin_last_own(state);
        } else {
            changed = input_edit_move_up(input);
        }
        break;
    case SDLK_DOWN:      changed = input_edit_move_down(input); break;
    case SDLK_HOME:      changed = input_edit_move_home(input); break;
    case SDLK_END:       changed = input_edit_move_end(input); break;
    default:             break;
    }
    if (text_edited && state->modal == MODAL_NONE) {
        app_draft_save_active(state);
        app_prod_on_composer_edit(state);
    }
    state->needs_redraw |= changed;
}

static void app_dispatch_sdl_event(AppState *state, const SDL_Event *event) {
    switch (event->type) {
    case SDL_EVENT_QUIT:
        state->should_quit = true;
        break;
    case SDL_EVENT_TEXT_INPUT:
        if (state->viewer.is_open) {
            break;  // Its keys (Space, F) are commands, not typing.
        }
        if (input_edit_insert(app_focused_input(state), str_from_cstr(event->text.text))) {
            state->needs_redraw = true;
            if (state->modal == MODAL_NONE) {
                app_draft_save_active(state);
                app_prod_on_composer_edit(state);
            }
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        app_handle_key(state, &event->key);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event->button.button == SDL_BUTTON_X1) {
            app_nav_back(state);
        } else if (event->button.button == SDL_BUTTON_X2) {
            app_nav_forward(state);
        }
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
    case SDL_EVENT_AUDIO_DEVICE_ADDED:
    case SDL_EVENT_AUDIO_DEVICE_REMOVED:
    case SDL_EVENT_CAMERA_DEVICE_ADDED:
    case SDL_EVENT_CAMERA_DEVICE_REMOVED:
    case SDL_EVENT_CAMERA_DEVICE_APPROVED:
    case SDL_EVENT_CAMERA_DEVICE_DENIED:
        app_call_on_sdl_event(state, event);
        state->needs_redraw = true;
        break;
    default:
        if (event->type == state->media_event_type) {
            app_media_on_user_event(state, event);
        }
        break;
    }
}

void app_handle_sdl_event(AppState *state, const SDL_Event *event) {
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
        app_presence_note_input(state);  // Part 15: back from away.
        break;
    default:
        break;
    }
    app_dispatch_sdl_event(state, event);
    if (state->modal == MODAL_SEARCH) {
        app_search_on_query_changed(state);  // Search as you type; unchanged text is a no-op.
    } else if (state->modal == MODAL_QUICK_SWITCHER) {
        app_quick_switcher_rebuild(state);
    }
}

static bool app_hit_is_picker(UiHitKind kind) {
    return kind == UI_HIT_EMOJI_BUTTON || kind == UI_HIT_THREAD_EMOJI_BUTTON ||
           kind == UI_HIT_PICKER_PANEL || kind == UI_HIT_PICKER_TAB ||
           kind == UI_HIT_PICKER_ITEM || kind == UI_HIT_PICKER_ADD_EMOTE ||
           kind == UI_HIT_ADD_REACTION || kind == UI_HIT_THREAD_ADD_REACTION;
}

// A click on a picture opens it full size; on a video or audio control it
// plays or pauses.
static void app_click_media(AppState *state, uint32_t row) {
    bool is_image = row < state->window.count && state->window.items[row].has_attachment &&
                    state->window.items[row].attachment.kind == ATTACH_KIND_IMAGE;
    if (is_image) {
        app_media_open_viewer(state, row);
    } else {
        app_media_toggle_play(state, row);
    }
}

static void app_click_thread_media(AppState *state, uint32_t index) {
    if (!state->thread.is_open) {
        return;
    }
    bool is_image = false;
    if (index == APP_THREAD_ROOT_MEDIA_INDEX) {
        is_image = state->thread.root_has_attachment &&
                   state->thread.root_attachment.kind == ATTACH_KIND_IMAGE;
    } else if (index < state->thread.window.count && state->thread.window.items[index].has_attachment) {
        is_image = state->thread.window.items[index].attachment.kind == ATTACH_KIND_IMAGE;
    }
    if (is_image) {
        app_media_thread_open_viewer(state, index);
    } else {
        app_media_thread_toggle_play(state, index);
    }
}

static void app_click_add_reaction(AppState *state, uint32_t row) {
    if (row < state->window.count) {
        app_emoji_open_picker(state, state->window.items[row].id);
    }
}

// The Members dialog lists the active channel's members in Directory order.
static void app_click_remove_member(AppState *state, uint32_t position) {
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL) {
        return;
    }
    size_t first = 0;
    size_t count = dir_channel_members(&state->dir, channel->id, &first);
    if (position < count) {
        app_group_kick(state, state->dir.members[first + position].user_id);
    }
}

void app_handle_click(AppState *state, const UiHit *hit) {
    selection_clear(&state->selection);  // Clicking anything else deselects.
    if (state->is_picker_open && !app_hit_is_picker(hit->kind)) {
        app_emoji_close_picker(state);  // A click anywhere else dismisses it.
    }
    if (state->prod.b != NULL && state->prod.b->is_send_later_menu_open &&
        hit->kind != UI_HIT_SEND_LATER_MENU && hit->kind != UI_HIT_SEND_LATER_PRESET) {
        state->prod.b->is_send_later_menu_open = false;
    }
    // The "•••" message menu is one-shot: any click (including picking one
    // of its items, which acts on hit->index, not on the menu) dismisses it.
    if (state->prod.b != NULL && state->prod.b->msg_menu_message_id != 0 && hit->kind != UI_HIT_MSG_MORE) {
        state->prod.b->msg_menu_message_id = 0;
        state->needs_redraw = true;
    }
    switch (hit->kind) {
    case UI_HIT_WORKSPACE_TILE:
        if (hit->index < state->rail.count) {
            state->requested_workspace = hit->index + 1u;  // main.c switches.
        }
        break;
    case UI_HIT_WORKSPACE_ADD:
        state->wants_add_workspace = true;
        break;
    case UI_HIT_WORKSPACE_INVITE_CREATE:
        app_workspace_create_invite(state);
        break;
    case UI_HIT_CHANNEL:
        if (hit->index < state->dir.channel_count) {
            app_switch_channel(state, state->dir.channels[hit->index].id);
        }
        break;
    case UI_HIT_NEW_CHANNEL:    app_modal_open(state, MODAL_CREATE_CHANNEL); break;
    case UI_HIT_NEW_DM:         app_modal_open(state, MODAL_NEW_DM); break;
    case UI_HIT_MEMBER:
    case UI_HIT_USER_CARD:
        // Part 15: a person opens their profile card ("Message" opens the DM).
        if (hit->index < state->dir.user_count) {
            app_user_card_open(state, state->dir.users[hit->index].id);
        }
        break;
    case UI_HIT_ACCOUNT_ACTION:
        app_account_on_action(state, (AccountAction)(hit->index >> 16), hit->index & 0xFFFFu);
        break;
    case UI_HIT_CHANNEL_ACTION:
        app_channels_on_action(state, (ChannelAction)(hit->index >> 16), hit->index & 0xFFFFu);
        break;
    case UI_HIT_POLISH_ACTION:
        app_polish_on_action(state, (PolishAction)(hit->index >> 16), hit->index & 0xFFFFu);
        break;
    case UI_HIT_ADMIN_ACTION:
        app_admin_on_action(state, (AdminAction)(hit->index >> 16), hit->index & 0xFFFFu);
        break;
    case UI_HIT_MODAL_CLOSE:    app_modal_close(state); break;
    case UI_HIT_INVITE:         app_modal_open(state, MODAL_INVITE); break;
    case UI_HIT_MODAL_SUBMIT:   app_modal_submit(state); break;
    case UI_HIT_MODAL_CANCEL:
    case UI_HIT_MODAL_BACKDROP: app_modal_close(state); break;
    case UI_HIT_MODAL_PANEL:    break;
    case UI_HIT_MODAL_FIELD:    app_modal_focus(state, hit->index); break;
    case UI_HIT_AUTH_MODE:
        if (state->modal == MODAL_SIGN_IN && hit->index <= (uint32_t)AUTH_MODE_RESET) {
            app_auth_set_mode(state, (AuthMode)hit->index);
        }
        break;
    case UI_HIT_PROFILE_OPEN:
        state->settings_tab = SETTINGS_TAB_PROFILE;
        app_modal_open(state, MODAL_PROFILE);
        break;
    case UI_HIT_SETTINGS_OPEN:
        state->settings_tab = SETTINGS_TAB_APPEARANCE;
        app_modal_open(state, MODAL_PROFILE);
        break;
    case UI_HIT_SETTINGS_TAB:
        if (hit->index < (uint32_t)SETTINGS_TAB_COUNT && hit->index != (uint32_t)state->settings_tab) {
            // Tabs share the dialog's fields: never carry text (or a
            // password) from one tab into another.
            app_modal_clear_fields(state);
            state->modal_error[0] = '\0';
            state->sec.result[0] = '\0';
            state->settings_tab = (SettingsTab)hit->index;
            if (state->settings_tab == SETTINGS_TAB_DEVICES) {
                app_call_refresh_devices(state);
            } else if (state->settings_tab == SETTINGS_TAB_PROFILE) {
                app_profile_open(state);
            } else if (state->settings_tab == SETTINGS_TAB_NOTIFICATIONS) {
                app_settings_notify_fill(state);
            }
        }
        break;
    case UI_HIT_THEME_SELECT_PRESET:  app_prefs_select_preset(state, hit->index); break;
    case UI_HIT_THEME_SELECT_CUSTOM:  app_prefs_select_custom(state, hit->index); break;
    case UI_HIT_THEME_IMPORT:         app_media_pick_theme_file(state); break;
    case UI_HIT_ZOOM_OUT:             app_prefs_step_zoom(state, -(int32_t)UI_ZOOM_STEP_PCT); break;
    case UI_HIT_ZOOM_IN:              app_prefs_step_zoom(state, (int32_t)UI_ZOOM_STEP_PCT); break;
    case UI_HIT_ZOOM_RESET:           app_prefs_set_zoom(state, UI_ZOOM_DEFAULT_PCT); break;
    case UI_HIT_DENSITY_SET:
        if (hit->index <= (uint32_t)UI_DENSITY_COMPACT) {
            app_prefs_set_density(state, (UiDensity)hit->index);
        }
        break;
    case UI_HIT_REDUCED_MOTION_TOGGLE: app_prefs_toggle_reduced_motion(state); break;
    case UI_HIT_LINK_UNFURL_TOGGLE:
        app_prefs_toggle_link_unfurling(state);
        if (state->prefs.link_unfurling) {
            app_unfurl_scan_window(state);
        }
        break;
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
    case UI_HIT_THREAD_MENTION_INSERT:
        if (state->thread.is_open && state->modal == MODAL_NONE) {
            state->thread.has_focus = true;
            if (input_edit_insert(&state->thread.input, str_from_cstr("@"))) {
                app_draft_save_active(state);
            }
        }
        break;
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
    case UI_HIT_THREAD_FIELD:
        if (state->thread.is_open) {
            state->thread.has_focus = true;
        }
        break;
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
    case UI_HIT_THREAD_CLOSE:
        app_thread_close(state);
        break;
    case UI_HIT_THREAD_BROADCAST_TOGGLE:
        if (state->thread.is_open) {
            state->thread.broadcast_to_channel = !state->thread.broadcast_to_channel;
        }
        break;
    case UI_HIT_THREAD_EMOJI_BUTTON:
        if (state->thread.is_open) {
            state->thread.has_focus = true;
            app_emoji_open_picker_in(state, 0, true);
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
    case UI_HIT_THREAD_MEDIA_PLAY:
        app_click_thread_media(state, hit->index);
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
        if (state->prod.b != NULL) {
            state->prod.b->is_later_view_open = false;
            state->prod.b->is_scheduled_view_open = false;
        }
        app_threads_view_open(state);
        break;
    case UI_HIT_THREADS_ITEM:
        if (hit->index < state->threads_view.count) {
            const AppThreadSummary *sum = &state->threads_view.items[hit->index];
            app_thread_open(state, sum->channel_id, sum->message_id);
        }
        break;
    case UI_HIT_AVATAR_PICK:    app_profile_pick_avatar(state); break;
    case UI_HIT_AVATAR_REMOVE:  app_profile_remove_avatar(state); break;
    case UI_HIT_SIGN_OUT:
        app_profile_discard_edit(state);
        state->modal = MODAL_NONE;
        app_modal_clear_fields(state);
        app_auth_sign_out(state);
        break;
    case UI_HIT_ATTACH:
        state->thread.has_focus = false;
        app_media_pick_file_in(state, false);
        break;
    case UI_HIT_MEDIA_PLAY:     app_click_media(state, hit->index); break;
    case UI_HIT_MEDIA_EXPAND:   app_media_open_viewer(state, hit->index); break;
    case UI_HIT_VIEWER_BACKDROP:
    case UI_HIT_VIEWER_CLOSE:   app_media_close_viewer(state); break;
    case UI_HIT_VIEWER_PANEL:   break;
    case UI_HIT_VIEWER_PICTURE:
    case UI_HIT_VIEWER_PLAY:    app_media_viewer_toggle_play(state); break;
    case UI_HIT_VIEWER_SCRUB:   app_media_viewer_scrub(state, hit->fraction); break;
    case UI_HIT_VIEWER_FULLSCREEN: app_media_viewer_toggle_fullscreen(state); break;
    case UI_HIT_VIEWER_SAVE:    app_media_viewer_save(state); break;
    case UI_HIT_MEDIA_SCRUB:    app_media_scrub(state, hit->index, hit->fraction); break;
    case UI_HIT_MEDIA_SAVE:     app_media_save(state, hit->index); break;
    case UI_HIT_EMOJI_BUTTON:
        state->thread.has_focus = false;
        app_emoji_open_picker_in(state, 0, false);
        break;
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
    case UI_HIT_CALL_VOICE:     app_call_start(state, false); break;
    case UI_HIT_CALL_VIDEO:     app_call_start(state, true); break;
    case UI_HIT_CALL_ACCEPT:    app_call_accept(state, false); break;
    case UI_HIT_CALL_ACCEPT_VIDEO: app_call_accept(state, true); break;
    case UI_HIT_CALL_DECLINE:   app_call_hangup(state, PROTO_CALL_END_DECLINED); break;
    case UI_HIT_CALL_MUTE:      app_call_toggle_mute(state); break;
    case UI_HIT_CALL_CAMERA:    app_call_toggle_camera(state); break;
    case UI_HIT_CALL_SCREEN:    app_call_toggle_screen_share(state); break;
    case UI_HIT_CALL_BLUR:      app_call_toggle_blur(state); break;
    case UI_HIT_CALL_HANGUP:    app_call_hangup(state, PROTO_CALL_END_NORMAL); break;
    case UI_HIT_CALL_DEVICES:   app_modal_open(state, MODAL_CALL_DEVICES); break;
    case UI_HIT_CALL_RELAY:     app_call_toggle_relay_only(state); break;
    case UI_HIT_CALL_PICK_MIC:  app_call_select_mic(state, hit->index); break;
    case UI_HIT_CALL_PICK_SPEAKER: app_call_select_speaker(state, hit->index); break;
    case UI_HIT_CALL_PICK_CAMERA:  app_call_select_camera(state, hit->index); break;
    case UI_HIT_HUDDLE_TOGGLE:     app_huddle_toggle_current(state); break;
    case UI_HIT_HUDDLE_MUTE:       app_huddle_toggle_mute(state); break;
    case UI_HIT_HUDDLE_VIDEO:      app_huddle_toggle_video(state); break;
    case UI_HIT_HUDDLE_SCREEN:     app_huddle_toggle_screen_share(state); break;
    case UI_HIT_HUDDLE_RECORD:     app_huddle_toggle_recording(state); break;
    case UI_HIT_HUDDLE_BLUR:       app_huddle_toggle_blur(state); break;
    case UI_HIT_HUDDLE_CAPTIONS:   app_huddle_toggle_captions(state); break;
    case UI_HIT_HUDDLE_THREAD:     app_huddle_open_thread(state); break;
    case UI_HIT_HUDDLE_LEAVE:      app_huddle_leave(state); break;
    case UI_HIT_HUDDLE_CLEAR_ANNOTATE: app_huddle_clear_annotations(state); break;
    case UI_HIT_E2EE_TRUST_KEY:    app_e2ee_trust_active_dm_peer(state); break;
    case UI_HIT_SEARCH_OPEN:       app_modal_open(state, MODAL_SEARCH); break;
    case UI_HIT_SEARCH_RESULT:
        if (state->modal == MODAL_QUICK_SWITCHER) {
            app_quick_switcher_activate(state, hit->index);
        } else {
            app_search_open_selected(state, hit->index);
        }
        break;
    case UI_HIT_MEMBERS_OPEN:      app_modal_open(state, MODAL_MEMBERS); break;
    case UI_HIT_MEMBER_REMOVE:     app_click_remove_member(state, hit->index); break;
    case UI_HIT_LEAVE_CHANNEL:
        app_group_leave_active(state);
        app_modal_close(state);
        break;
    case UI_HIT_MSG_PIN:              app_prod_toggle_pin(state, hit->index); break;
    case UI_HIT_MSG_MARK_UNREAD:      app_prod_mark_unread(state, hit->index); break;
    case UI_HIT_MSG_COPY_LINK:        app_prod_copy_link(state, hit->index); break;
    case UI_HIT_PINS_OPEN:            app_prod_toggle_pins_panel(state); break;
    case UI_HIT_PINS_CLOSE:
        if (state->prod.is_pins_open) {
            app_prod_toggle_pins_panel(state);
        }
        break;
    case UI_HIT_PIN_JUMP:             app_prod_pin_jump(state, hit->index); break;
    case UI_HIT_PIN_UNPIN:            app_prod_pin_unpin(state, hit->index); break;
    case UI_HIT_UNREADS_FILTER:       app_prod_toggle_unreads_filter(state); break;
    case UI_HIT_JUMP_UNREAD:          app_prod_jump_to_unread(state); break;
    case UI_HIT_READ_RECEIPTS_TOGGLE: app_prefs_toggle_read_receipts(state); break;
    case UI_HIT_LATER_VIEW:           app_prod_open_later_view(state); break;
    case UI_HIT_SCHEDULED_VIEW:       app_prod_open_scheduled_view(state); break;
    case UI_HIT_LATER_TAB:
        if (hit->index <= (uint32_t)BOOKMARK_ARCHIVED) {
            app_prod_set_later_tab(state, (BookmarkStatus)hit->index);
        }
        break;
    case UI_HIT_BOOKMARK_JUMP:        app_prod_bookmark_jump(state, hit->index); break;
    case UI_HIT_BOOKMARK_STATUS:
        app_prod_bookmark_set_status(state, hit->index / 4u, (BookmarkStatus)(hit->index % 4u));
        break;
    case UI_HIT_BOOKMARK_REMOVE:      app_prod_bookmark_remove(state, hit->index); break;
    case UI_HIT_REMINDER_SNOOZE:      app_prod_reminder_snooze(state, hit->index); break;
    case UI_HIT_REMINDER_COMPLETE:    app_prod_reminder_complete(state, hit->index); break;
    case UI_HIT_REMINDER_REMOVE:      app_prod_reminder_remove(state, hit->index); break;
    case UI_HIT_REMINDER_JUMP:        app_prod_reminder_jump(state); break;
    case UI_HIT_SCHEDULED_EDIT:       app_prod_scheduled_edit(state, hit->index); break;
    case UI_HIT_SCHEDULED_SEND_NOW:   app_prod_scheduled_send_now(state, hit->index); break;
    case UI_HIT_SCHEDULED_CANCEL:     app_prod_scheduled_cancel(state, hit->index); break;
    case UI_HIT_MSG_SAVE_LATER:       app_prod_save_later(state, hit->index); break;
    case UI_HIT_MSG_REMIND:           app_prod_open_remind_modal(state, hit->index); break;
    case UI_HIT_MSG_FORWARD:          app_prod_open_forward_modal(state, hit->index); break;
    case UI_HIT_MSG_QUOTE:            app_prod_quote_message(state, hit->index); break;
    case UI_HIT_MSG_TRANSLATE:        app_prod_translate_message(state, hit->index); break;
    case UI_HIT_MSG_MORE:             app_prod_toggle_msg_menu(state, hit->index); break;
    case UI_HIT_MSG_REPORT:
        if (state->prod.b != NULL) {
            state->prod.b->msg_menu_message_id = 0;
        }
        app_report_open(state, hit->index);
        break;
    case UI_HIT_SEND_LATER_MENU:      app_prod_toggle_send_later_menu(state); break;
    case UI_HIT_SEND_LATER_PRESET:    app_prod_schedule_preset(state, hit->index); break;
    case UI_HIT_SNIPPET_OPEN:         app_prod_open_snippet_modal(state); break;
    case UI_HIT_SNIPPET_TOGGLE:       app_prod_snippet_toggle_expand(state, hit->index); break;
    case UI_HIT_SNIPPET_COPY:         app_prod_snippet_copy(state, hit->index); break;
    case UI_HIT_SNIPPET_SAVE:         app_media_save(state, hit->index); break;
    case UI_HIT_TRANSLATE_DISMISS:    app_prod_translate_dismiss(state, hit->index); break;
    case UI_HIT_REMIND_PRESET:        app_prod_remind_preset(state, hit->index); break;
    case UI_HIT_FORWARD_TARGET:       app_prod_forward_to_channel(state, hit->index); break;
    case UI_HIT_SNIPPET_LANG_PREV:    app_prod_snippet_cycle_lang(state, -1); break;
    case UI_HIT_SNIPPET_LANG_NEXT:    app_prod_snippet_cycle_lang(state, 1); break;
    case UI_HIT_TRANSLATE_TOGGLE:     app_prefs_toggle_translate(state); break;
    case UI_HIT_TRANSLATE_CONFIGURE:  app_prod_open_translate_config(state); break;
    case UI_HIT_NONE:                 break;
    }
    state->needs_redraw = true;
}

// ===========================================================================
// Feed text selection
// ===========================================================================

void app_select_begin(AppState *state, uint64_t message_id, uint32_t offset, uint32_t clicks) {
    int64_t row = mw_find(&state->window, message_id);
    if (row < 0) {
        return;
    }
    if (state->is_picker_open) {
        app_emoji_close_picker(state);
    }
    StrSlice body = mw_msg_body(&state->window, &state->window.items[row]);
    size_t start = offset;
    size_t end = offset;
    if (clicks == 2) {
        selection_word_bounds(body, offset, &start, &end);
    } else if (clicks >= 3) {
        start = 0;
        end = body.len;
    }
    selection_begin(&state->selection, message_id, (uint32_t)start, (uint32_t)end);
    InputEdit *input = app_focused_input(state);
    input_edit_select_range(input, input->cursor, input->cursor);  // One selection at a time.
    state->needs_redraw = true;
}

void app_select_drag(AppState *state, uint64_t message_id, uint32_t offset) {
    if (!state->selection.is_dragging) {
        return;
    }
    TextPos focus = {message_id, offset};
    bool has_moved = focus.message_id != state->selection.focus.message_id ||
                     focus.offset != state->selection.focus.offset;
    selection_extend(&state->selection, focus);
    state->needs_redraw |= has_moved;
}

void app_select_release(AppState *state) {
    state->is_input_dragging = false;
    state->selection.is_dragging = false;
    if (selection_is_empty(&state->selection)) {
        selection_clear(&state->selection);  // A plain click selects nothing.
    }
}

// ===========================================================================
// Input field selection (mouse)
// ===========================================================================

void app_input_press(AppState *state, size_t offset, uint32_t clicks, bool is_shift) {
    selection_clear(&state->selection);  // One selection at a time.
    if (state->is_picker_open) {
        app_emoji_close_picker(state);
    }
    InputEdit *input = app_focused_input(state);
    size_t start = offset;
    size_t end = offset;
    if (clicks == 2) {
        selection_word_bounds(input_edit_text(input), offset, &start, &end);
    } else if (clicks >= 3) {
        start = 0;
        end = input->len;
    } else if (is_shift) {
        start = input->anchor;
    }
    input_edit_select_range(input, start, end);
    state->is_input_dragging = true;
    state->needs_redraw = true;
}

void app_input_drag(AppState *state, size_t offset) {
    if (!state->is_input_dragging) {
        return;
    }
    InputEdit *input = app_focused_input(state);
    state->needs_redraw |= input_edit_select_range(input, input->anchor, offset);
}
