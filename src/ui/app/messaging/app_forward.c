#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/bigbuf.h"
#include "ui/app/personal/app_productivity_internal.h"

void app_prod_quote_message(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ChatMessage *msg = app_prod_b_row(state, row);
    if (msg == NULL || msg->is_deleted) {
        return;
    }
    state->prod.b->msg_menu_message_id = 0;
    const DirUser *author = dir_find_user(&state->dir, msg->author_id);
    StrSlice author_s = (author != NULL) ? str_from_cstr(author->name)
                                         : mw_msg_author(&state->window, msg);
    char quoted[PROTO_MAX_TEXT_BYTES + 1];
    size_t qlen = prod_format_quote(author_s, mw_msg_body(&state->window, msg), quoted, sizeof(quoted));
    if (qlen > 0) {
        state->thread.has_focus = false;
        input_edit_insert(&state->input, str_make(quoted, qlen));
        app_draft_save_active(state);
        state->needs_redraw = true;
    }
}

bool app_prod_set_forward_body(AppState *state, StrSlice body) {
    if (state == NULL || state->prod.b == NULL) {
        return false;
    }
    AppProdB *b = state->prod.b;
    if (b->forward_body == NULL) {
        b->forward_body = malloc(PROTO_MAX_TEXT_BYTES + 1u);
        if (b->forward_body == NULL) {
            return false;
        }
    }
    app_prod_b_copy_cstr(b->forward_body, PROTO_MAX_TEXT_BYTES + 1u, body);
    b->forward_body_len = strlen(b->forward_body);
    return true;
}

void app_prod_open_forward_modal(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ChatMessage *msg = app_prod_b_row(state, row);
    if (msg == NULL || msg->is_deleted) {
        return;
    }
    AppProdB *b = state->prod.b;
    b->msg_menu_message_id = 0;
    const DirUser *author = dir_find_user(&state->dir, msg->author_id);
    StrSlice a = (author != NULL) ? str_from_cstr(author->name) : mw_msg_author(&state->window, msg);
    app_prod_b_copy_cstr(b->forward_author, sizeof(b->forward_author), a);
    const DirChannel *src = dir_find_channel(&state->dir, state->active_channel_id);
    app_prod_b_copy_cstr(b->forward_source_chan, sizeof(b->forward_source_chan),
                         str_from_cstr((src != NULL) ? src->name : "channel"));
    if (!app_prod_set_forward_body(state, mw_msg_body(&state->window, msg))) {
        return;
    }
    const Attachment *att = mw_msg_attachment(&state->window, msg);
    b->forward_has_att = att != NULL;
    if (att != NULL) {
        b->forward_att = *att;
    } else {
        memset(&b->forward_att, 0, sizeof(b->forward_att));
    }
    b->forward_confirm_channel_id = 0;
    state->modal = MODAL_FORWARD;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

static size_t app_prod_b_forward_text(const AppProdB *b, StrSlice attachment_name, char *out, size_t cap) {
    StrSlice body = (b->forward_body != NULL) ? str_make(b->forward_body, b->forward_body_len) : str_make("", 0);
    return prod_format_forward(str_from_cstr(b->forward_source_chan), str_from_cstr(b->forward_author),
                               body, attachment_name, out, cap);
}

static bool app_prod_b_forward_read_attachment(AppState *state, const DirChannel *target) {
    AppProdB *b = state->prod.b;
    b->forward_pending_target_channel_id = target->id;
    MediaJob job = {0};
    job.type = MEDIA_JOB_READ;
    memcpy(job.sha256, b->forward_att.sha256, ATTACH_SHA256_BYTES);
    job.size = b->forward_att.size;
    if (!app_media_submit_job(state, &job)) {
        b->forward_pending_target_channel_id = 0;
        return false;
    }
    state->modal = MODAL_NONE;
    state->needs_redraw = true;
    return true;
}

static bool app_prod_b_forward_must_wait(AppState *state, const DirChannel *target) {
    AppProdB *b = state->prod.b;
    bool is_confirmed = b->forward_confirm_channel_id == target->id;
    b->forward_confirm_channel_id = 0;
    state->modal_error[0] = '\0';
    const char *block_reason = app_e2ee_send_block_reason(state, target);
    if (block_reason != NULL) {
        snprintf(state->modal_error, sizeof(state->modal_error), "%s", block_reason);
        return true;
    }
    if (is_confirmed || !app_group_has_key_notice(state, target)) {
        return false;
    }
    b->forward_confirm_channel_id = target->id;
    return true;
}

void app_prod_forward_to_channel(AppState *state, uint32_t channel_index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (channel_index >= state->dir.channel_count) {
        return;
    }
    const DirChannel *target = &state->dir.channels[channel_index];
    if (state->conn_status != CONN_STATUS_ONLINE) {
        return;
    }
    if (app_prod_b_forward_must_wait(state, target)) {
        state->needs_redraw = true;
        return;
    }
    if (b->forward_has_att && app_prod_b_forward_read_attachment(state, target)) {
        return;
    }
    char fwd_text[PROTO_MAX_TEXT_BYTES + 1];
    StrSlice att_name = b->forward_has_att ? str_from_cstr(b->forward_att.name) : str_make("", 0);
    size_t flen = app_prod_b_forward_text(b, att_name, fwd_text, sizeof(fwd_text));
    ErrCode err = app_prod_b_send_text_direct(state, target, str_make(fwd_text, flen));
    if (err != ERR_OK) {
        LOG_WARN("could not forward a message: %s", err_str(err));
    }
    state->modal = MODAL_NONE;
    state->needs_redraw = true;
}

void app_prod_b_forward_on_prepared(AppState *state, const DirChannel *channel, MediaResult *result) {
    const Attachment *att = &result->data.prepared.attachment;
    char fwd_text[PROTO_MAX_TEXT_BYTES + 1];
    size_t flen = app_prod_b_forward_text(state->prod.b, str_from_cstr(att->name), fwd_text, sizeof(fwd_text));
    app_prod_b_send_prepared_e2ee(state, channel, str_make(fwd_text, flen), att, &result->data.prepared.bytes);
}

bool app_prod_b_forward_on_read(AppState *state, const MediaResult *result) {
    AppProdB *b = state->prod.b;
    if (b->forward_pending_target_channel_id == 0 || !b->forward_has_att ||
        !attachment_sha_equal(b->forward_att.sha256, result->sha256)) {
        return false;
    }
    uint64_t target_id = b->forward_pending_target_channel_id;
    b->forward_pending_target_channel_id = 0;
    if (result->err != ERR_OK || result->data.read.bytes == NULL) {
        return true;
    }
    uint8_t *copy = bigbuf_alloc(result->data.read.len);
    if (copy == NULL) {
        return true;
    }
    memcpy(copy, result->data.read.bytes, result->data.read.len);
    MediaJob job = {0};
    job.type = MEDIA_JOB_PREPARE_MEMORY;
    job.bytes = copy;
    job.size = result->data.read.len;
    job.encrypt_e2ee = true;
    job.channel_id = target_id;
    job.stage_token = APP_FORWARD_STAGE_TOKEN;
    app_prod_b_copy_cstr(job.path, sizeof(job.path), str_from_cstr(b->forward_att.name));
    if (!app_media_submit_job(state, &job)) {
        LOG_WARN("could not forward an attachment: the worker is busy");
    }
    return true;
}
