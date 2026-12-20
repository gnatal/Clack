#include <stdlib.h>
#include <string.h>

#include "ui/app/personal/app_productivity_internal.h"

int64_t app_prod_b_wall_ms(void) {
    SDL_Time now = 0;
    if (!SDL_GetCurrentTime(&now)) {
        return 0;
    }
    return (int64_t)(now / 1000000);
}

void app_prod_b_copy_cstr(char *dst, size_t cap, StrSlice src) {
    if (cap == 0) {
        return;
    }
    size_t n = (src.len < cap) ? src.len : (cap - 1u);
    if (n > 0 && src.ptr != NULL) {
        memcpy(dst, src.ptr, n);
    }
    dst[n] = '\0';
}

void app_prod_b_copy_single_line(char *dst, size_t cap, StrSlice src) {
    if (cap == 0) {
        return;
    }
    size_t n = 0;
    for (size_t i = 0; i < src.len && n + 1 < cap; i++) {
        char c = src.ptr[i];
        if (c == '\n' || c == '\r' || c == '\t') {
            c = ' ';
        }
        dst[n++] = c;
    }
    dst[n] = '\0';
}

const ChatMessage *app_prod_b_row(const AppState *state, uint32_t row) {
    if (state == NULL || row >= state->window.count) {
        return NULL;
    }
    const ChatMessage *msg = &state->window.items[row];
    return (msg->id != 0 && !mw_id_is_pending(msg->id)) ? msg : NULL;
}

void app_prod_b_invalidate_msg_height(AppState *state, uint64_t message_id) {
    int64_t idx = mw_find(&state->window, message_id);
    if (idx >= 0 && (size_t)idx < state->window.count) {
        state->window.items[idx].height = 0.0f;
        state->window.items[idx].height_width = 0.0f;
    }
}

ErrCode app_prod_b_send_text_direct(AppState *state, const DirChannel *channel, StrSlice text) {
    if (channel->dm_peer_id != 0) {
        uint64_t nonce = ++state->next_client_nonce;
        return app_e2ee_send_dm_text(state, channel, nonce, text);
    }
    uint64_t nonce = ++state->next_client_nonce;
    return app_group_send_text(state, channel, nonce, text);
}

ErrCode app_prod_b_init(AppState *state) {
    if (state == NULL) {
        return ERR_INVALID_ARG;
    }
    AppProdB *b = calloc(1, sizeof(*b));
    if (b == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    b->next_local_reminder_id = 1u;
    b->snippet_lang = SYNTAX_LANG_PLAIN;
    state->prod.b = b;
    return ERR_OK;
}

void app_prod_b_shutdown(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    app_prod_b_translations_release(b);
    app_prod_b_snippets_release(b);
    free(b);
    state->prod.b = NULL;
}

void app_prod_b_on_channel_switch(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    b->is_later_view_open = false;
    b->is_scheduled_view_open = false;
    b->is_send_later_menu_open = false;
    b->msg_menu_message_id = 0;
}

void app_prod_b_on_welcome(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_SCHEDULED_LIST;
    app_send_command(state, &cmd);
}

void app_prod_b_on_disconnected(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    state->prod.b->is_send_later_menu_open = false;
}

void app_prod_b_on_net_event(AppState *state, const NetEvent *evt) {
    if (state == NULL || state->prod.b == NULL || evt == NULL) {
        return;
    }
    switch (evt->type) {
    case NET_EVT_SCHEDULED_ITEM:      app_prod_b_on_scheduled_item(state, evt); break;
    case NET_EVT_SCHEDULED_LIST_DONE: state->needs_redraw = true; break;
    case NET_EVT_BOOKMARK_SYNC:       app_prod_b_on_bookmark_sync(state, evt); break;
    default: break;
    }
}

void app_prod_b_send_prepared_e2ee(AppState *state, const DirChannel *ch, StrSlice caption,
                                   const Attachment *att, uint8_t **bytes_ptr) {
    uint8_t *env = malloc(SK_MAX_ENVELOPE_BYTES);
    if (env == NULL) {
        app_notice(state, "Out of memory.");
        return;
    }
    size_t env_len = 0;
    ErrCode err = (ch->dm_peer_id != 0)
                      ? app_e2ee_seal_attachment(state, ch, 0u, false, caption, att,
                                                 env, SK_MAX_ENVELOPE_BYTES, &env_len)
                      : app_group_seal_attachment(state, ch, 0u, false, caption, att,
                                                  env, SK_MAX_ENVELOPE_BYTES, &env_len);
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        err = net_command_make_e2ee_upload_ex(ch->id, 0u, false, att->e2ee.cipher_sha256,
                                              att->e2ee.cipher_size, bytes_make(env, env_len),
                                              bytes_ptr, &cmd);
    }
    free(env);
    if (err == ERR_OK) {
        err = transport_send(state->transport, &cmd);
    }
    if (err == ERR_OK) {
        Attachment tracked = *att;
        memcpy(tracked.sha256, att->e2ee.cipher_sha256, ATTACH_SHA256_BYTES);
        tracked.size = att->e2ee.cipher_size;
        app_media_track_upload(state, &tracked);
    } else {
        net_command_release(&cmd);
        app_notice(state, "Upload failed (%s).", err_str(err));
    }
}

bool app_prod_b_on_media_prepared(AppState *state, MediaResult *result) {
    if (state == NULL || state->prod.b == NULL || result == NULL) {
        return false;
    }
    AppProdB *b = state->prod.b;
    bool is_snippet = (b->pending_snippet_stage_token != 0 &&
                       result->data.prepared.stage_token == b->pending_snippet_stage_token);
    if (!is_snippet && result->data.prepared.stage_token != APP_FORWARD_STAGE_TOKEN) {
        return false;
    }
    if (result->err != ERR_OK) {
        if (is_snippet) {
            b->pending_snippet_stage_token = 0;
        }
        app_notice(state, "Could not prepare encrypted payload (%s).", err_str(result->err));
        return true;
    }
    const DirChannel *ch = dir_find_channel(&state->dir, result->data.prepared.channel_id);
    if (ch == NULL) {
        return true;
    }
    if (is_snippet) {
        b->pending_snippet_stage_token = 0;
        app_prod_b_send_prepared_e2ee(state, ch, str_from_cstr(b->pending_snippet_caption),
                                      &result->data.prepared.attachment,
                                      &result->data.prepared.bytes);
    } else {
        app_prod_b_forward_on_prepared(state, ch, result);
    }
    return true;
}

bool app_prod_b_on_media_read(AppState *state, MediaResult *result) {
    if (state == NULL || state->prod.b == NULL || result == NULL) {
        return false;
    }
    return app_prod_b_forward_on_read(state, result) || app_prod_b_snippet_on_read(state, result);
}

void app_prod_toggle_msg_menu(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ChatMessage *msg = app_prod_b_row(state, row);
    if (msg == NULL) {
        state->prod.b->msg_menu_message_id = 0;
        return;
    }
    state->prod.b->msg_menu_message_id =
        (state->prod.b->msg_menu_message_id == msg->id) ? 0u : msg->id;
    state->needs_redraw = true;
}
