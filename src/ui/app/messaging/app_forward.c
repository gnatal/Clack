#include <string.h>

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
    b->forward_channel_id = state->active_channel_id;
    b->forward_message_id = msg->id;
    const DirUser *author = dir_find_user(&state->dir, msg->author_id);
    StrSlice a = (author != NULL) ? str_from_cstr(author->name) : mw_msg_author(&state->window, msg);
    app_prod_b_copy_cstr(b->forward_author, sizeof(b->forward_author), a);
    const DirChannel *src = dir_find_channel(&state->dir, state->active_channel_id);
    app_prod_b_copy_cstr(b->forward_source_chan, sizeof(b->forward_source_chan),
                         str_from_cstr((src != NULL) ? src->name : "channel"));
    app_prod_b_copy_cstr(b->forward_body, sizeof(b->forward_body), mw_msg_body(&state->window, msg));
    b->forward_body_len = strlen(b->forward_body);
    b->forward_has_att = msg->has_attachment;
    if (msg->has_attachment) {
        b->forward_att = msg->attachment;
    } else {
        memset(&b->forward_att, 0, sizeof(b->forward_att));
    }
    state->modal = MODAL_FORWARD;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

static size_t app_prod_b_forward_text(const AppProdB *b, StrSlice attachment_name, char *out, size_t cap) {
    return prod_format_forward(str_from_cstr(b->forward_source_chan), str_from_cstr(b->forward_author),
                               str_make(b->forward_body, b->forward_body_len), attachment_name, out, cap);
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
    app_notice(state, "Preparing attachment to forward to %s...", target->name);
    state->needs_redraw = true;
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
        app_notice(state, "Connect to forward messages.");
        return;
    }
    if (b->forward_has_att && app_prod_b_forward_read_attachment(state, target)) {
        return;
    }
    char fwd_text[PROTO_MAX_TEXT_BYTES + 1];
    StrSlice att_name = b->forward_has_att ? str_from_cstr(b->forward_att.name) : str_make("", 0);
    size_t flen = app_prod_b_forward_text(b, att_name, fwd_text, sizeof(fwd_text));
    ErrCode err = app_prod_b_send_text_direct(state, target, str_make(fwd_text, flen));
    state->modal = MODAL_NONE;
    if (err == ERR_OK) {
        app_notice(state, "Forwarded to %s.", target->name);
    } else if (target->dm_peer_id == 0) {
        app_notice(state, "Could not forward (%s).", err_str(err));
    }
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
        app_notice(state, "Could not read cached attachment (%s).", err_str(result->err));
        return true;
    }
    uint8_t *copy = bigbuf_alloc(result->data.read.len);
    if (copy == NULL) {
        app_notice(state, "Out of memory.");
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
        app_notice(state, "Worker busy; could not forward attachment.");
    }
    return true;
}
