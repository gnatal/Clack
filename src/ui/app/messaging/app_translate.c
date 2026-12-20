#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui/app/personal/app_productivity_internal.h"

static void app_prod_b_wake(void *userdata) {
    AppState *state = userdata;
    if (state != NULL && state->wake_fn != NULL) {
        state->wake_fn(state->wake_userdata);
    }
}

static AppTranslationEntry *app_prod_b_find_translation(AppProdB *b, uint64_t message_id, bool alloc) {
    AppTranslationEntry *empty = NULL;
    for (size_t i = 0; i < APP_TRANSLATE_CACHE_CAP; i++) {
        if (b->translations[i].is_used && b->translations[i].message_id == message_id) {
            return &b->translations[i];
        }
        if (empty == NULL && !b->translations[i].is_used) {
            empty = &b->translations[i];
        }
    }
    if (!alloc) {
        return NULL;
    }
    if (empty == NULL) {
        empty = &b->translations[0];
        free(empty->text);
        memset(empty, 0, sizeof(*empty));
    }
    empty->is_used = true;
    empty->message_id = message_id;
    return empty;
}

const AppTranslationEntry *app_prod_translation_lookup(const AppState *state, uint64_t message_id) {
    if (state == NULL || state->prod.b == NULL || message_id == 0) {
        return NULL;
    }
    return app_prod_b_find_translation(state->prod.b, message_id, false);
}

static void app_prod_b_submit_translate(AppState *state, uint64_t message_id, StrSlice text) {
    AppProdB *b = state->prod.b;
    if (b == NULL || message_id == 0 || text.len == 0) {
        return;
    }
    if (b->translate_worker == NULL) {
        if (translate_worker_start(app_prod_b_wake, state, &b->translate_worker) != ERR_OK) {
            app_notice(state, "Could not start translation worker.");
            return;
        }
    }
    AppTranslationEntry *entry = app_prod_b_find_translation(b, message_id, true);
    if (entry != NULL) {
        free(entry->text);
        entry->text = NULL;
        entry->text_len = 0;
        entry->is_pending = true;
        entry->is_error = false;
        app_prod_b_copy_cstr(entry->lang, sizeof(entry->lang),
                             str_from_cstr(state->prefs.translate_lang));
        app_prod_b_invalidate_msg_height(state, message_id);
    }
    if (!translate_worker_submit(b->translate_worker, message_id,
                                 str_from_cstr(state->prefs.translate_url),
                                 str_from_cstr(state->prefs.translate_lang), text)) {
        if (entry != NULL) {
            entry->is_pending = false;
            entry->is_error = true;
        }
        app_notice(state, "Translation queue is busy or URL is invalid.");
    }
    state->needs_redraw = true;
}

void app_prod_translate_message(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ChatMessage *msg = app_prod_b_row(state, row);
    if (msg == NULL || msg->is_deleted) {
        return;
    }
    StrSlice body = mw_msg_body(&state->window, msg);
    if (body.len == 0) {
        return;
    }
    AppProdB *b = state->prod.b;
    b->msg_menu_message_id = 0;
    if (!state->prefs.translate_enabled || !state->prefs.translate_consented) {
        b->translate_pending_msg_id = msg->id;
        app_prod_b_copy_cstr(b->translate_pending_text, sizeof(b->translate_pending_text), body);
        app_prod_open_translate_config(state);
        return;
    }
    app_prod_b_submit_translate(state, msg->id, body);
}

void app_prod_open_translate_config(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    state->modal = MODAL_TRANSLATE_NOTICE;
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    input_edit_insert(&state->modal_inputs[0], str_from_cstr(state->prefs.translate_url));
    input_edit_insert(&state->modal_inputs[1], str_from_cstr(state->prefs.translate_lang));
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

void app_prod_translate_notice_confirm(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    StrSlice url = input_edit_trimmed(&state->modal_inputs[0]);
    StrSlice lang = input_edit_trimmed(&state->modal_inputs[1]);
    UnfurlParsedUrl parsed = {0};
    if (!translate_validate_url(url, &parsed)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Invalid endpoint URL (use http:// or https://).");
        state->needs_redraw = true;
        return;
    }
    if (!translate_lang_is_valid(lang)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Invalid target language code (e.g. 'en', 'es', 'fr').");
        state->needs_redraw = true;
        return;
    }
    app_prefs_set_translate_config(state, url, lang, true);
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
    AppProdB *b = state->prod.b;
    if (b->translate_pending_msg_id != 0 && b->translate_pending_text[0] != '\0') {
        app_prod_b_submit_translate(state, b->translate_pending_msg_id,
                                    str_from_cstr(b->translate_pending_text));
        b->translate_pending_msg_id = 0;
        b->translate_pending_text[0] = '\0';
    }
    state->needs_redraw = true;
}

void app_prod_translate_dismiss(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL || row >= state->window.count) {
        return;
    }
    uint64_t mid = state->window.items[row].id;
    AppTranslationEntry *e = app_prod_b_find_translation(state->prod.b, mid, false);
    if (e != NULL) {
        free(e->text);
        memset(e, 0, sizeof(*e));
        app_prod_b_invalidate_msg_height(state, mid);
        state->needs_redraw = true;
    }
}

void app_prod_b_drain_translate(AppState *state) {
    if (state == NULL || state->prod.b == NULL || state->prod.b->translate_worker == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    TranslateResult res = {0};
    while (translate_worker_poll(b->translate_worker, &res)) {
        AppTranslationEntry *e = app_prod_b_find_translation(b, res.message_id, true);
        if (e != NULL) {
            free(e->text);
            e->text = NULL;
            e->text_len = 0;
            e->is_pending = false;
            app_prod_b_copy_cstr(e->lang, sizeof(e->lang), str_from_cstr(res.lang));
            if (res.status == ERR_OK && res.text != NULL) {
                e->text = res.text;
                e->text_len = res.text_len;
                res.text = NULL;
                e->is_error = false;
            } else {
                e->is_error = true;
            }
            app_prod_b_invalidate_msg_height(state, res.message_id);
        }
        translate_result_release(&res);
        state->needs_redraw = true;
    }
}

void app_prod_b_translations_release(AppProdB *b) {
    translate_worker_stop(&b->translate_worker);
    for (size_t i = 0; i < APP_TRANSLATE_CACHE_CAP; i++) {
        free(b->translations[i].text);
        b->translations[i].text = NULL;
    }
}
