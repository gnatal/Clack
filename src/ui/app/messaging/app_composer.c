#include <string.h>
#include <time.h>

#include "ui/app/input/app_input_internal.h"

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

static void app_composer_reset_suggestions(AppState *state) {
    state->autocomplete_dismissed_at = SIZE_MAX;
    state->autocomplete_index = 0;
}

static void app_composer_reset(AppState *state) {
    input_edit_clear(&state->input);
    app_draft_save_active(state);
    app_composer_reset_suggestions(state);
}

static bool app_composer_may_send(AppState *state, const DirChannel *channel) {
    if (app_active_is_archived(state)) {
        app_notice(state, "This channel is archived: it is read-only.");
        return false;
    }
    if (state->editing_message_id == 0 && !app_may_post(state, channel, false)) {
        app_notice(state, "Only this channel's managers can post here.");
        return false;
    }
    return true;
}

static void app_queue_offline(AppState *state, uint64_t channel_id, uint64_t nonce, uint64_t edit_target_id,
                              StrSlice text) {
    AppOutboxItem item = {0};
    item.client_nonce = nonce;
    item.channel_id = channel_id;
    item.target_message_id = edit_target_id;
    item.msg_kind = (uint8_t)((edit_target_id != 0) ? PROTO_MSG_EDIT : PROTO_MSG_POST);
    item.created_at_ms = app_input_wall_clock_ms();
    size_t n = (text.len <= PROTO_MAX_TEXT_BYTES) ? text.len : PROTO_MAX_TEXT_BYTES;
    memcpy(item.body, text.ptr, n);
    item.body[n] = '\0';
    item.body_len = n;
    app_outbox_enqueue_local(state, &item);
}

static void app_send_edit(AppState *state, const DirChannel *channel, uint64_t nonce, StrSlice text) {
    uint64_t target_id = state->editing_message_id;
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_queue_offline(state, channel->id, nonce, target_id, text);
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
}

static void app_show_pending(AppState *state, uint64_t nonce, StrSlice text) {
    if (state->window.has_newer) {
        return;
    }
    static char display[PROTO_MAX_TEXT_BYTES];
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    ChatMessageInput pending = {0};
    pending.author_id = state->self_user_id;
    pending.author = str_from_cstr((self != NULL) ? self->name : state->config.user_name);
    pending.body = app_display_text(text, display, sizeof(display));
    pending.sent_at_ms = app_input_wall_clock_ms();
    mw_insert_pending(&state->window, nonce, &pending);
}

static void app_send_post(AppState *state, const DirChannel *channel, uint64_t nonce, StrSlice text) {
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_queue_offline(state, channel->id, nonce, 0, text);
        app_composer_reset(state);
        app_notice(state, "Offline: message queued and will send on reconnect.");
        return;
    }
    ErrCode err = (channel->dm_peer_id != 0) ? app_e2ee_send_dm_text(state, channel, nonce, text)
                                             : app_group_send_text(state, channel, nonce, text);
    if (err != ERR_OK) {
        if (channel->dm_peer_id == 0) {
            app_notice(state, "Could not send message (%s).", err_str(err));
        }
        return;
    }
    app_show_pending(state, nonce, text);
    app_composer_reset(state);
    state->should_scroll_to_bottom = true;
}

void app_send_input(AppState *state) {
    StrSlice text = input_edit_trimmed(&state->input);
    const DirChannel *channel = app_active_channel(state);
    if (channel == NULL || !app_composer_may_send(state, channel)) {
        return;
    }
    bool is_editing = state->editing_message_id != 0;
    app_prod_on_own_send(state);
    if (!is_editing && state->attachments.count > 0) {
        if (app_media_send_staged(state, channel, 0u, false, text, false)) {
            app_composer_reset(state);
            state->should_scroll_to_bottom = true;
        }
        return;
    }
    if (text.len == 0) {
        return;
    }
    if (!is_editing && app_prod_try_remind_command(state, text)) {
        app_composer_reset_suggestions(state);
        return;
    }
    uint64_t nonce = app_next_nonce(state);
    if (is_editing) {
        app_send_edit(state, channel, nonce, text);
    } else {
        app_send_post(state, channel, nonce, text);
    }
}
