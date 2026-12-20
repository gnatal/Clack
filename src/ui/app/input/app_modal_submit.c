#include <stdio.h>
#include <string.h>

#include "crypto/crypto.h"
#include "ui/app/input/app_input_internal.h"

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

void app_search_open_selected(AppState *state, uint32_t hit) {
    if (hit < state->search.hit_count) {
        app_search_activate(state, hit);
        app_modal_close(state);
    }
}

static void app_submit_settings(AppState *state) {
    if (state->settings_tab == SETTINGS_TAB_PROFILE) {
        app_profile_submit(state);
    } else if (state->settings_tab == SETTINGS_TAB_NOTIFICATIONS) {
        app_settings_notify_submit(state);
    }
}

static void app_submit_recovery_key(AppState *state) {
    app_sec_backup_restore(state, input_edit_trimmed(&state->modal_inputs[0]));
    crypto_wipe(&state->modal_inputs[0], sizeof(state->modal_inputs[0]));
    input_edit_clear(&state->modal_inputs[0]);
}

static void app_submit_name(AppState *state) {
    char buf[PROTO_MAX_NAME_BYTES + 2];
    bool is_channel = state->modal == MODAL_CREATE_CHANNEL;
    size_t len = app_normalize_name(input_edit_trimmed(&state->modal_inputs[0]), is_channel, buf, sizeof(buf));
    StrSlice name = str_make(buf, len);
    if (is_channel) {
        app_submit_create_channel(state, name);
    } else if (state->modal == MODAL_INVITE) {
        app_submit_invite(state, name);
    } else {
        app_submit_new_dm(state, name);
    }
}

void app_modal_submit(AppState *state) {
    switch (state->modal) {
    case MODAL_CREATE_CHANNEL:
    case MODAL_INVITE:
    case MODAL_NEW_DM:           app_submit_name(state); break;
    case MODAL_SEARCH:
    case MODAL_FILES_BROWSER:    app_search_open_selected(state, state->search.selected); break;
    case MODAL_QUICK_SWITCHER:   app_quick_switcher_activate(state, state->quick_switcher.selected); break;
    case MODAL_SHORTCUTS:
    case MODAL_MEMBERS:          app_modal_close(state); break;
    case MODAL_ADD_EMOTE:
        app_emoji_submit_emote_name(state, input_edit_trimmed(&state->modal_inputs[0]));
        break;
    case MODAL_SIGN_IN:          app_auth_submit(state); break;
    case MODAL_PROFILE:          app_submit_settings(state); break;
    case MODAL_STATUS:           app_status_submit(state); break;
    case MODAL_CHANNELS:         app_channels_submit(state); break;
    case MODAL_ADMIN:
    case MODAL_REPORT:           app_admin_submit(state); break;
    case MODAL_DEVICE_LINK:      app_submit_recovery_key(state); break;
    case MODAL_REMIND:           app_prod_remind_submit_custom(state); break;
    case MODAL_SCHEDULE_CUSTOM:  app_prod_schedule_submit_custom(state); break;
    case MODAL_CREATE_SNIPPET:   app_prod_snippet_submit(state); break;
    case MODAL_TRANSLATE_NOTICE: app_prod_translate_notice_confirm(state); break;
    case MODAL_FORWARD:
    case MODAL_CALL_DEVICES:
    case MODAL_CHANNEL_NOTIFY:
    case MODAL_NONE:             break;
    }
    state->needs_redraw = true;
}
