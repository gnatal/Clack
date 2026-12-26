#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/bigbuf.h"
#include "ui/app/personal/app_productivity_internal.h"

void app_prod_open_snippet_modal(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    state->modal = MODAL_CREATE_SNIPPET;
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_inputs[1].multiline = true;
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

void app_prod_snippet_cycle_lang(AppState *state, int32_t delta) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    int32_t cur = (int32_t)state->prod.b->snippet_lang;
    int32_t next = (cur + delta) % (int32_t)SNIPPET_LANG_COUNT;
    if (next < 0) {
        next += (int32_t)SNIPPET_LANG_COUNT;
    }
    state->prod.b->snippet_lang = (SyntaxLang)next;
    state->needs_redraw = true;
}

static void app_prod_b_snippet_error(AppState *state, const char *text) {
    snprintf(state->modal_error, sizeof(state->modal_error), "%s", text);
    state->needs_redraw = true;
}

static bool app_prod_b_snippet_upload(AppState *state, uint64_t channel_id, StrSlice title, StrSlice body) {
    AppProdB *b = state->prod.b;
    uint8_t *buf = bigbuf_alloc(body.len);
    if (buf == NULL) {
        app_prod_b_snippet_error(state, "Out of memory.");
        return false;
    }
    memcpy(buf, body.ptr, body.len);
    uint32_t token = ++state->next_stage_token;
    MediaJob job = {0};
    job.type = MEDIA_JOB_PREPARE_MEMORY;
    job.bytes = buf;
    job.size = body.len;
    job.encrypt_e2ee = true;
    job.channel_id = channel_id;
    job.stage_token = token;
    snippet_make_filename(title, b->snippet_lang, job.path, sizeof(job.path));
    if (!app_media_submit_job(state, &job)) {
        app_prod_b_snippet_error(state, "Worker queue busy; try again.");
        return false;
    }
    b->pending_snippet_stage_token = token;
    return true;
}

void app_prod_snippet_submit(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    const DirChannel *ch = app_active_channel(state);
    if (ch == NULL) {
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_prod_b_snippet_error(state, "Connect to share snippets.");
        return;
    }
    const char *block_reason = app_e2ee_send_block_reason(state, ch);
    if (block_reason != NULL) {
        app_prod_b_snippet_error(state, block_reason);
        return;
    }
    StrSlice title = input_edit_trimmed(&state->modal_inputs[0]);
    StrSlice body = input_edit_text(&state->modal_inputs[1]);
    if (body.len == 0) {
        app_prod_b_snippet_error(state, "Snippet body cannot be empty.");
        return;
    }
    char caption[256];
    size_t cap_len = 0;
    ErrCode err = snippet_format_caption(b->snippet_lang, snippet_count_lines(body), title, caption,
                                         sizeof(caption), &cap_len);
    if (err != ERR_OK) {
        app_prod_b_snippet_error(state, "Invalid snippet title.");
        return;
    }
    if (!app_prod_b_snippet_upload(state, ch->id, title, body)) {
        return;
    }
    app_prod_b_copy_cstr(b->pending_snippet_caption, sizeof(b->pending_snippet_caption),
                         str_make(caption, cap_len));
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

static AppSnippetCacheEntry *app_prod_b_find_snippet_slot(AppProdB *b, const uint8_t *sha256,
                                                          bool allocate) {
    AppSnippetCacheEntry *empty = NULL;
    for (size_t i = 0; i < APP_SNIPPET_CACHE_CAP; i++) {
        if (b->snippet_cache[i].is_used &&
            attachment_sha_equal(b->snippet_cache[i].sha256, sha256)) {
            return &b->snippet_cache[i];
        }
        if (empty == NULL && !b->snippet_cache[i].is_used) {
            empty = &b->snippet_cache[i];
        }
    }
    if (!allocate) {
        return NULL;
    }
    if (empty == NULL) {
        empty = &b->snippet_cache[0];
        free(empty->text);
        memset(empty, 0, sizeof(*empty));
    }
    empty->is_used = true;
    memcpy(empty->sha256, sha256, ATTACH_SHA256_BYTES);
    return empty;
}

const AppSnippetCacheEntry *app_prod_snippet_lookup(const AppState *state, const uint8_t *sha256) {
    if (state == NULL || state->prod.b == NULL || sha256 == NULL) {
        return NULL;
    }
    return app_prod_b_find_snippet_slot(state->prod.b, sha256, false);
}

void app_prod_snippet_request_load(AppState *state, const uint8_t *sha256, uint64_t size) {
    if (state == NULL || state->prod.b == NULL || sha256 == NULL ||
        size == 0 || size > SNIPPET_MAX_BODY_BYTES) {
        return;
    }
    AppSnippetCacheEntry *e = app_prod_b_find_snippet_slot(state->prod.b, sha256, true);
    if (e == NULL || e->is_loading || e->is_loaded || e->has_failed) {
        return;
    }
    MediaJob job = {0};
    job.type = MEDIA_JOB_READ;
    memcpy(job.sha256, sha256, ATTACH_SHA256_BYTES);
    job.size = size;
    if (app_media_submit_job(state, &job)) {
        e->is_loading = true;
    }
}

void app_prod_snippet_toggle_expand(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL || row >= state->window.count) {
        return;
    }
    const ChatMessage *msg = &state->window.items[row];
    const Attachment *att = mw_msg_attachment(&state->window, msg);
    if (att == NULL) {
        return;
    }
    AppSnippetCacheEntry *e = app_prod_b_find_snippet_slot(state->prod.b, att->sha256, true);
    if (e != NULL) {
        e->is_expanded = !e->is_expanded;
        if (!e->is_loaded && !e->is_loading) {
            app_prod_snippet_request_load(state, att->sha256, att->size);
        }
        app_prod_b_invalidate_msg_height(state, msg->id);
        state->needs_redraw = true;
    }
}

void app_prod_snippet_copy(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL || row >= state->window.count) {
        return;
    }
    const ChatMessage *msg = &state->window.items[row];
    const Attachment *att = mw_msg_attachment(&state->window, msg);
    if (att == NULL) {
        return;
    }
    const AppSnippetCacheEntry *e = app_prod_snippet_lookup(state, att->sha256);
    if (e == NULL || !e->is_loaded || e->text == NULL) {
        return;
    }
    if (!SDL_SetClipboardText(e->text)) {
        LOG_WARN("could not copy to the clipboard: %s", SDL_GetError());
    }
}

static bool app_prod_b_snippet_store_text(AppSnippetCacheEntry *entry, const MediaResult *result) {
    size_t len = result->data.read.len;
    const char *bytes = (const char *)result->data.read.bytes;
    if (result->err != ERR_OK || bytes == NULL || len > SNIPPET_MAX_BODY_BYTES || !utf8_is_valid(bytes, len)) {
        return false;
    }
    free(entry->text);
    entry->text = malloc(len + 1u);
    if (entry->text == NULL) {
        return false;
    }
    memcpy(entry->text, bytes, len);
    entry->text[len] = '\0';
    entry->text_len = len;
    return true;
}

bool app_prod_b_snippet_on_read(AppState *state, const MediaResult *result) {
    AppSnippetCacheEntry *e = app_prod_b_find_snippet_slot(state->prod.b, result->sha256, false);
    if (e == NULL || !e->is_loading) {
        return false;
    }
    e->is_loading = false;
    if (!app_prod_b_snippet_store_text(e, result)) {
        e->has_failed = true;
        return true;
    }
    e->is_loaded = true;
    e->has_failed = false;
    for (size_t i = 0; i < state->window.count; i++) {
        const ChatMessage *msg = &state->window.items[i];
        const Attachment *att = mw_msg_attachment(&state->window, msg);
        if (att != NULL && attachment_sha_equal(att->sha256, result->sha256)) {
            app_prod_b_invalidate_msg_height(state, msg->id);
        }
    }
    state->needs_redraw = true;
    return true;
}

void app_prod_b_snippets_release(AppProdB *b) {
    for (size_t i = 0; i < APP_SNIPPET_CACHE_CAP; i++) {
        free(b->snippet_cache[i].text);
        b->snippet_cache[i].text = NULL;
    }
}
