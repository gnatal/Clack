// Part 12 wiring: Threads, Threads View, Edit/Delete, Persistent Drafts,
// Offline Compose Queue, Clickable Links, and Opt-In Client-Side Unfurling.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/grow.h"
#include "core/log.h"
#include "ui/app_internal.h"
#include "ui/rich_text.h"

static int64_t app_msg_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t app_msg_next_nonce(AppState *state) {
    state->next_client_nonce++;
    if (state->next_client_nonce == 0) {
        state->next_client_nonce = 1u;
    }
    return state->next_client_nonce;
}

// ===========================================================================
// Persistent Drafts
// ===========================================================================

// One more slot at the end of the drafts array, or NULL at the cap / out of memory.
static AppDraft *app_draft_append(AppState *state) {
    void *items = state->drafts;
    ErrCode err = grow_reserve(&items, &state->draft_cap, state->draft_count + 1u, sizeof(AppDraft), APP_MAX_DRAFTS);
    state->drafts = items;
    if (err != ERR_OK) {
        return NULL;
    }
    return &state->drafts[state->draft_count++];
}

static AppOutboxItem *app_outbox_append(AppState *state) {
    void *items = state->outbox;
    ErrCode err = grow_reserve(&items, &state->outbox_cap, state->outbox_count + 1u, sizeof(AppOutboxItem),
                               APP_MAX_OUTBOX);
    state->outbox = items;
    if (err != ERR_OK) {
        return NULL;
    }
    return &state->outbox[state->outbox_count++];
}

static AppDraft *app_draft_find(AppState *state, uint64_t channel_id, uint64_t thread_root_id) {
    if (state->drafts == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < state->draft_count; i++) {
        if (state->drafts[i].channel_id == channel_id &&
            state->drafts[i].thread_root_id == thread_root_id) {
            return &state->drafts[i];
        }
    }
    return NULL;
}

static void app_draft_set_mem(AppState *state, uint64_t channel_id, uint64_t thread_root_id,
                              StrSlice body) {
    if (channel_id == 0) {
        return;
    }
    AppDraft *slot = app_draft_find(state, channel_id, thread_root_id);
    if (body.len == 0) {
        if (slot != NULL) {
            size_t idx = (size_t)(slot - state->drafts);
            state->drafts[idx] = state->drafts[state->draft_count - 1u];
            state->draft_count--;
        }
        return;
    }
    if (slot == NULL) {
        slot = app_draft_append(state);
        if (slot == NULL) {
            return;
        }
    }
    memset(slot, 0, sizeof(*slot));
    slot->channel_id = channel_id;
    slot->thread_root_id = thread_root_id;
    size_t n = (body.len <= INPUT_EDIT_MAX_BYTES) ? body.len : INPUT_EDIT_MAX_BYTES;
    memcpy(slot->body, body.ptr, n);
    slot->body[n] = '\0';
    slot->body_len = n;
}

void app_draft_on_loaded(const DbDraft *draft, void *userdata) {
    AppState *state = userdata;
    app_draft_set_mem(state, draft->channel_id, draft->parent_id, draft->body);
}

void app_draft_save_active(AppState *state) {
    if (state->store == NULL) {
        return;
    }
    if (state->active_channel_id != 0 && state->editing_message_id == 0) {
        StrSlice text = input_edit_text(&state->input);
        app_draft_set_mem(state, state->active_channel_id, 0, text);
        store_save_draft(state->store, state->active_channel_id, 0, text);
    }
    if (state->thread.is_open && state->thread.channel_id != 0 && state->thread.root_id != 0) {
        StrSlice ttext = input_edit_text(&state->thread.input);
        app_draft_set_mem(state, state->thread.channel_id, state->thread.root_id, ttext);
        store_save_draft(state->store, state->thread.channel_id, state->thread.root_id, ttext);
    }
}

void app_draft_restore_channel(AppState *state, uint64_t channel_id) {
    input_edit_clear(&state->input);
    const AppDraft *d = app_draft_find(state, channel_id, 0);
    if (d != NULL && d->body_len > 0) {
        input_edit_insert(&state->input, str_make(d->body, d->body_len));
    }
}

static void app_draft_restore_thread(AppState *state, uint64_t channel_id, uint64_t root_id) {
    input_edit_clear(&state->thread.input);
    const AppDraft *d = app_draft_find(state, channel_id, root_id);
    if (d != NULL && d->body_len > 0) {
        input_edit_insert(&state->thread.input, str_make(d->body, d->body_len));
    }
}

bool app_channel_has_draft_or_outbox(const AppState *state, uint64_t channel_id) {
    if (channel_id == 0) {
        return false;
    }
    if (state->drafts != NULL) {
        for (size_t i = 0; i < state->draft_count; i++) {
            if (state->drafts[i].channel_id == channel_id && state->drafts[i].body_len > 0) {
                return true;
            }
        }
    }
    if (state->outbox != NULL) {
        for (size_t i = 0; i < state->outbox_count; i++) {
            if (state->outbox[i].channel_id == channel_id) {
                return true;
            }
        }
    }
    return false;
}

// ===========================================================================
// Offline Compose Queue (pending_outbox)
// ===========================================================================

void app_outbox_on_loaded(const DbOutboxItem *entry, void *userdata) {
    AppState *state = userdata;
    AppOutboxItem *dst = app_outbox_append(state);
    if (dst == NULL) {
        return;
    }
    memset(dst, 0, sizeof(*dst));
    dst->client_nonce = entry->client_nonce;
    dst->channel_id = entry->channel_id;
    dst->parent_id = entry->parent_id;
    dst->target_message_id = entry->target_message_id;
    dst->msg_kind = entry->msg_kind;
    dst->broadcast_to_channel = entry->broadcast_to_channel;
    dst->created_at_ms = entry->created_at_ms;
    size_t n = (entry->body.len <= PROTO_MAX_TEXT_BYTES) ? entry->body.len : PROTO_MAX_TEXT_BYTES;
    if (n > 0) {
        memcpy(dst->body, entry->body.ptr, n);
    }
    dst->body[n] = '\0';
    dst->body_len = n;
}

static void app_outbox_show_item(AppState *state, MessageWindow *win, const AppOutboxItem *item) {
    if (item->msg_kind != (uint8_t)PROTO_MSG_POST || win->has_newer) {
        return;
    }
    static char display[PROTO_MAX_TEXT_BYTES];
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    ChatMessageInput msg = {0};
    msg.author_id = state->self_user_id;
    msg.author = (self != NULL) ? str_from_cstr(self->name) : str_from_cstr(state->config.user_name);
    msg.body = app_display_text(str_make(item->body, item->body_len), display, sizeof(display));
    msg.sent_at_ms = item->created_at_ms;
    msg.parent_id = item->parent_id;
    msg.broadcast_to_channel = item->broadcast_to_channel;
    mw_insert_queued(win, item->client_nonce, &msg);
}

void app_outbox_repopulate_window(AppState *state, uint64_t channel_id, uint64_t parent_id) {
    if (state->outbox == NULL || channel_id == 0) {
        return;
    }
    for (size_t i = 0; i < state->outbox_count; i++) {
        const AppOutboxItem *it = &state->outbox[i];
        if (it->channel_id != channel_id || it->msg_kind != (uint8_t)PROTO_MSG_POST) {
            continue;
        }
        if (parent_id == 0) {
            if (it->parent_id == 0 || it->broadcast_to_channel) {
                app_outbox_show_item(state, &state->window, it);
            }
        } else if (it->parent_id == parent_id) {
            app_outbox_show_item(state, &state->thread.window, it);
        }
    }
}

void app_outbox_enqueue_local(AppState *state, const AppOutboxItem *item) {
    AppOutboxItem *slot = app_outbox_append(state);
    if (slot == NULL) {
        app_notice(state, "Offline queue is full.");
        return;
    }
    *slot = *item;
    if (state->store != NULL) {
        DbOutboxItem db_entry = {
            .client_nonce = item->client_nonce,
            .channel_id = item->channel_id,
            .parent_id = item->parent_id,
            .target_message_id = item->target_message_id,
            .msg_kind = item->msg_kind,
            .broadcast_to_channel = item->broadcast_to_channel,
            .body = str_make(item->body, item->body_len),
            .created_at_ms = item->created_at_ms,
        };
        store_outbox_enqueue(state->store, &db_entry);
    }
    if (item->channel_id == state->active_channel_id &&
        (item->parent_id == 0 || item->broadcast_to_channel)) {
        app_outbox_show_item(state, &state->window, item);
        state->should_scroll_to_bottom = true;
    }
    if (state->thread.is_open && item->channel_id == state->thread.channel_id &&
        item->parent_id == state->thread.root_id && item->parent_id != 0) {
        app_outbox_show_item(state, &state->thread.window, item);
    }
    state->needs_redraw = true;
}

void app_outbox_flush(AppState *state) {
    if (state->conn_status != CONN_STATUS_ONLINE || state->outbox == NULL || state->outbox_count == 0) {
        return;
    }
    size_t i = 0;
    while (i < state->outbox_count) {
        AppOutboxItem *it = &state->outbox[i];
        const DirChannel *ch = dir_find_channel(&state->dir, it->channel_id);
        if (ch == NULL) {
            i++;
            continue;
        }
        StrSlice body = str_make(it->body, it->body_len);
        ErrCode err = (ch->dm_peer_id != 0)
                          ? app_e2ee_send_dm_action(state, ch, it->client_nonce,
                                                    (ProtoMsgKind)it->msg_kind, it->parent_id,
                                                    it->target_message_id, it->broadcast_to_channel,
                                                    body)
                          : app_group_send_action(state, ch, it->client_nonce,
                                                  (ProtoMsgKind)it->msg_kind, it->parent_id,
                                                  it->target_message_id, it->broadcast_to_channel,
                                                  body);
        if (err != ERR_OK) {
            // Keep in outbox (deterministic order: stop flushing this channel or retry later).
            i++;
            continue;
        }
        // Mark in-window queued entry as pending so MESSAGE_ACK reconciles it cleanly.
        if (it->channel_id == state->active_channel_id) {
            int64_t idx = mw_find_nonce(&state->window, it->client_nonce);
            if (idx >= 0) {
                state->window.items[idx].delivery = MSG_DELIVERY_PENDING;
            }
        }
        if (state->thread.is_open && it->channel_id == state->thread.channel_id) {
            int64_t tidx = mw_find_nonce(&state->thread.window, it->client_nonce);
            if (tidx >= 0) {
                state->thread.window.items[tidx].delivery = MSG_DELIVERY_PENDING;
            }
        }
        if (state->store != NULL) {
            store_outbox_remove(state->store, it->client_nonce);
        }
        memmove(&state->outbox[i], &state->outbox[i + 1u],
                (state->outbox_count - i - 1u) * sizeof(AppOutboxItem));
        state->outbox_count--;
    }
}

// ===========================================================================
// Threads & Threads View
// ===========================================================================

void app_thread_open(AppState *state, uint64_t channel_id, uint64_t root_id) {
    if (channel_id == 0 || root_id == 0) {
        return;
    }
    app_draft_save_active(state);
    state->threads_view.is_active = false;
    if (channel_id != state->active_channel_id) {
        app_switch_channel(state, channel_id);
    }

    app_media_clear_staged(state, true);
    AppThread *th = &state->thread;
    th->is_open = true;
    th->has_focus = true;
    th->channel_id = channel_id;
    th->root_id = root_id;
    th->broadcast_to_channel = false;
    th->root_author_id = 0;
    th->root_sent_at_ms = 0;
    th->root_edited_at_ms = 0;
    th->root_is_deleted = false;
    th->root_reply_count = 0;
    th->root_author[0] = '\0';
    th->root_body[0] = '\0';
    th->root_body_len = 0;
    th->root_has_attachment = false;
    memset(&th->root_attachment, 0, sizeof(th->root_attachment));

    int64_t idx = mw_find(&state->window, root_id);
    if (idx >= 0) {
        const ChatMessage *root = &state->window.items[idx];
        th->root_author_id = root->author_id;
        th->root_sent_at_ms = root->sent_at_ms;
        th->root_edited_at_ms = root->edited_at_ms;
        th->root_is_deleted = root->is_deleted;
        th->root_reply_count = root->reply_count;
        StrSlice author = mw_msg_author(&state->window, root);
        size_t alen = (author.len < PROTO_MAX_NAME_BYTES) ? author.len : PROTO_MAX_NAME_BYTES;
        memcpy(th->root_author, author.ptr, alen);
        th->root_author[alen] = '\0';
        StrSlice body = mw_msg_body(&state->window, root);
        size_t blen = (body.len < PROTO_MAX_TEXT_BYTES) ? body.len : PROTO_MAX_TEXT_BYTES;
        memcpy(th->root_body, body.ptr, blen);
        th->root_body[blen] = '\0';
        th->root_body_len = blen;
        th->root_has_attachment = root->has_attachment;
        if (root->has_attachment) {
            th->root_attachment = root->attachment;
        }
    }

    mw_reset(&th->window, channel_id);
    app_draft_restore_thread(state, channel_id, root_id);
    if (state->store != NULL) {
        th->page_request_id++;
        th->is_loading = (store_request_thread(state->store, th->page_request_id, channel_id,
                                               root_id, APP_PAGE_SIZE, state->self_user_id) == ERR_OK);
        store_follow_thread(state->store, channel_id, root_id, true);
    }
    app_outbox_repopulate_window(state, channel_id, root_id);
    state->needs_redraw = true;
}

void app_thread_close(AppState *state) {
    if (!state->thread.is_open) {
        return;
    }
    app_draft_save_active(state);
    app_media_clear_staged(state, true);
    state->thread.is_open = false;
    state->thread.has_focus = false;
    mw_reset(&state->thread.window, 0);
    input_edit_clear(&state->thread.input);
    state->needs_redraw = true;
}

void app_threads_view_open(AppState *state) {
    app_draft_save_active(state);
    state->threads_view.is_active = true;
    state->thread.has_focus = false;
    if (state->store != NULL) {
        state->threads_view.request_id++;
        state->threads_view.is_loading =
            (store_request_threads_list(state->store, state->threads_view.request_id,
                                        state->self_user_id, APP_THREADS_MAX_ITEMS) == ERR_OK);
    }
    state->needs_redraw = true;
}

bool app_messaging_on_page(AppState *state, const StorePage *page) {
    if (page->is_thread) {
        AppThread *th = &state->thread;
        if (th->is_open && page->request_id == th->page_request_id &&
            page->channel_id == th->channel_id && page->parent_id == th->root_id) {
            th->is_loading = false;
            if (!page->has_failed) {
                static char display[PROTO_MAX_TEXT_BYTES];
                for (uint32_t i = 0; i < page->count; i++) {
                    if (page->rows[i].id == th->root_id) {
                        th->root_author_id = page->rows[i].author_id;
                        th->root_sent_at_ms = page->rows[i].sent_at_ms;
                        th->root_edited_at_ms = page->rows[i].edited_at_ms;
                        th->root_is_deleted = page->rows[i].is_deleted;
                        th->root_reply_count = page->rows[i].reply_count;
                        StrSlice auth = store_page_author(page, i);
                        size_t alen = (auth.len < PROTO_MAX_NAME_BYTES) ? auth.len : PROTO_MAX_NAME_BYTES;
                        memcpy(th->root_author, auth.ptr, alen);
                        th->root_author[alen] = '\0';
                        StrSlice disp = app_display_text(store_page_body(page, i), display, sizeof(display));
                        size_t blen = (disp.len < PROTO_MAX_TEXT_BYTES) ? disp.len : PROTO_MAX_TEXT_BYTES;
                        memcpy(th->root_body, disp.ptr, blen);
                        th->root_body[blen] = '\0';
                        th->root_body_len = blen;
                        th->root_has_attachment = page->rows[i].has_attachment;
                        if (page->rows[i].has_attachment) {
                            th->root_attachment = page->rows[i].attachment;
                        } else {
                            memset(&th->root_attachment, 0, sizeof(th->root_attachment));
                        }
                        continue;
                    }
                    ChatMessageInput msg = {0};
                    msg.id = page->rows[i].id;
                    msg.author_id = page->rows[i].author_id;
                    msg.author = store_page_author(page, i);
                    msg.body = app_display_text(store_page_body(page, i), display, sizeof(display));
                    msg.sent_at_ms = page->rows[i].sent_at_ms;
                    msg.has_attachment = page->rows[i].has_attachment;
                    msg.attachment = page->rows[i].attachment;
                    msg.parent_id = page->rows[i].parent_id;
                    msg.broadcast_to_channel = page->rows[i].broadcast_to_channel;
                    msg.edited_at_ms = page->rows[i].edited_at_ms;
                    msg.is_deleted = page->rows[i].is_deleted;
                    mw_insert(&th->window, &msg, MW_TRIM_OLDEST);
                }
                app_emoji_apply_reactions(state, page);
                app_outbox_repopulate_window(state, th->channel_id, th->root_id);
            }
            state->needs_redraw = true;
        }
        return true;
    }
    if (page->is_threads_list) {
        AppThreadsView *tv = &state->threads_view;
        if (page->request_id == tv->request_id) {
            tv->is_loading = false;
            tv->count = 0;
            if (!page->has_failed) {
                for (uint32_t i = 0; i < page->count && tv->count < APP_THREADS_MAX_ITEMS; i++) {
                    AppThreadSummary *sum = &tv->items[tv->count++];
                    memset(sum, 0, sizeof(*sum));
                    sum->message_id = page->rows[i].id;
                    sum->channel_id = page->rows[i].channel_id;
                    sum->author_id = page->rows[i].author_id;
                    sum->sent_at_ms = page->rows[i].sent_at_ms;
                    sum->last_reply_at_ms = page->rows[i].last_reply_at_ms;
                    sum->reply_count = page->rows[i].reply_count;
                    StrSlice auth = store_page_author(page, i);
                    size_t alen = (auth.len < PROTO_MAX_NAME_BYTES) ? auth.len : PROTO_MAX_NAME_BYTES;
                    memcpy(sum->author, auth.ptr, alen);
                    sum->author[alen] = '\0';
                    StrSlice body = store_page_body(page, i);
                    if (page->rows[i].is_deleted) {
                        snprintf(sum->preview, sizeof(sum->preview), "This message was deleted.");
                    } else if (body.len == 0 && page->rows[i].has_attachment) {
                        snprintf(sum->preview, sizeof(sum->preview), "[Attachment] %s",
                                 page->rows[i].attachment.name);
                    } else {
                        size_t plen = utf8_floor_boundary(body.ptr, body.len, sizeof(sum->preview) - 1u);
                        memcpy(sum->preview, body.ptr, plen);
                        sum->preview[plen] = '\0';
                    }
                }
            }
            state->needs_redraw = true;
        }
        return true;
    }
    return false;
}

void app_send_thread_input(AppState *state) {
    AppThread *th = &state->thread;
    if (!th->is_open || th->root_id == 0) {
        return;
    }
    StrSlice text = input_edit_trimmed(&th->input);
    const DirChannel *ch = dir_find_channel(&state->dir, th->channel_id);
    if (ch == NULL) {
        return;
    }
    if (th->attachments.count > 0) {
        if (app_media_send_staged(state, ch, th->root_id, th->broadcast_to_channel, text, true)) {
            input_edit_clear(&th->input);
            th->broadcast_to_channel = false;
            app_draft_save_active(state);
            state->autocomplete_dismissed_at = SIZE_MAX;
            state->autocomplete_index = 0;
            state->needs_redraw = true;
        }
        return;
    }
    if (text.len == 0) {
        return;
    }
    uint64_t nonce = app_msg_next_nonce(state);
    bool broadcast = th->broadcast_to_channel;
    if (state->conn_status != CONN_STATUS_ONLINE) {
        AppOutboxItem item = {0};
        item.client_nonce = nonce;
        item.channel_id = ch->id;
        item.parent_id = th->root_id;
        item.msg_kind = (uint8_t)PROTO_MSG_POST;
        item.broadcast_to_channel = broadcast;
        item.created_at_ms = app_msg_clock_ms();
        size_t n = (text.len <= PROTO_MAX_TEXT_BYTES) ? text.len : PROTO_MAX_TEXT_BYTES;
        memcpy(item.body, text.ptr, n);
        item.body[n] = '\0';
        item.body_len = n;
        app_outbox_enqueue_local(state, &item);
        input_edit_clear(&th->input);
        app_draft_save_active(state);
        app_notice(state, "Offline: thread reply queued and will send on reconnect.");
        return;
    }

    ErrCode err = (ch->dm_peer_id != 0)
                      ? app_e2ee_send_dm_action(state, ch, nonce, PROTO_MSG_POST, th->root_id, 0,
                                                broadcast, text)
                      : app_group_send_action(state, ch, nonce, PROTO_MSG_POST, th->root_id, 0,
                                              broadcast, text);
    if (err != ERR_OK) {
        app_notice(state, "Could not send thread reply (%s).", err_str(err));
        return;
    }
    static char display[PROTO_MAX_TEXT_BYTES];
    const DirUser *self = dir_find_user(&state->dir, state->self_user_id);
    ChatMessageInput pending = {0};
    pending.author_id = state->self_user_id;
    pending.author = (self != NULL) ? str_from_cstr(self->name) : str_from_cstr(state->config.user_name);
    pending.body = app_display_text(text, display, sizeof(display));
    pending.sent_at_ms = app_msg_clock_ms();
    pending.parent_id = th->root_id;
    pending.broadcast_to_channel = broadcast;
    mw_insert_pending(&th->window, nonce, &pending);
    if (broadcast && ch->id == state->active_channel_id && !state->window.has_newer) {
        mw_insert_pending(&state->window, nonce, &pending);
        state->should_scroll_to_bottom = true;
    }
    input_edit_clear(&th->input);
    th->broadcast_to_channel = false;
    app_draft_save_active(state);
    state->needs_redraw = true;
}

// ===========================================================================
// Message Editing & Deletion
// ===========================================================================

void app_edit_begin(AppState *state, uint64_t message_id) {
    if (message_id == 0) {
        return;
    }
    int64_t idx = mw_find(&state->window, message_id);
    if (idx < 0) {
        return;
    }
    const ChatMessage *msg = &state->window.items[idx];
    if (msg->author_id != state->self_user_id || msg->is_deleted ||
        msg->delivery != MSG_DELIVERY_CONFIRMED) {
        return;
    }
    app_draft_save_active(state);
    state->editing_message_id = message_id;
    state->editing_channel_id = state->active_channel_id;
    state->thread.has_focus = false;
    input_edit_clear(&state->input);
    input_edit_insert(&state->input, mw_msg_body(&state->window, msg));
    state->needs_redraw = true;
}

void app_edit_begin_last_own(AppState *state) {
    const ChatMessage *last = mw_last_own_editable(&state->window, state->self_user_id);
    if (last != NULL) {
        app_edit_begin(state, last->id);
    }
}

void app_edit_cancel(AppState *state) {
    if (state->editing_message_id == 0) {
        return;
    }
    state->editing_message_id = 0;
    state->editing_channel_id = 0;
    app_draft_restore_channel(state, state->active_channel_id);
    state->needs_redraw = true;
}

void app_delete_message(AppState *state, uint64_t message_id) {
    const DirChannel *ch = app_active_channel(state);
    if (ch == NULL || message_id == 0) {
        return;
    }
    int64_t idx = mw_find(&state->window, message_id);
    if (idx < 0) {
        return;
    }
    const ChatMessage *msg = &state->window.items[idx];
    if (msg->author_id != state->self_user_id || msg->is_deleted ||
        msg->delivery != MSG_DELIVERY_CONFIRMED) {
        return;
    }
    if (state->editing_message_id == message_id) {
        app_edit_cancel(state);
    }
    uint64_t nonce = app_msg_next_nonce(state);
    if (state->conn_status != CONN_STATUS_ONLINE) {
        AppOutboxItem item = {0};
        item.client_nonce = nonce;
        item.channel_id = ch->id;
        item.target_message_id = message_id;
        item.msg_kind = (uint8_t)PROTO_MSG_DELETE;
        item.created_at_ms = app_msg_clock_ms();
        app_outbox_enqueue_local(state, &item);
        app_notice(state, "Offline: message deletion queued.");
        return;
    }
    ErrCode err = (ch->dm_peer_id != 0)
                      ? app_e2ee_send_dm_action(state, ch, nonce, PROTO_MSG_DELETE, 0, message_id,
                                                false, str_make("", 0))
                      : app_group_send_action(state, ch, nonce, PROTO_MSG_DELETE, 0, message_id,
                                              false, str_make("", 0));
    if (err != ERR_OK) {
        app_notice(state, "Could not delete message (%s).", err_str(err));
    }
}

// ===========================================================================
// Clickable Links, Code Copy & Opt-In Client-Side Unfurling
// ===========================================================================

void app_open_link(AppState *state, StrSlice url) {
    // Part 20: clickable #channel links jump straight to the referenced channel.
    if (url.len > 1u && url.ptr[0] == '#') {
        StrSlice ch_name = str_make(url.ptr + 1u, url.len - 1u);
        for (size_t i = 0; i < state->dir.channel_count; i++) {
            const DirChannel *ch = &state->dir.channels[i];
            if (ch->dm_peer_id == 0 && !ch->is_group_dm &&
                str_equals(str_from_cstr(ch->name), ch_name)) {
                app_switch_channel(state, ch->id);
                return;
            }
        }
        app_notice(state, "Channel not found in this workspace.");
        return;
    }
    if (!rich_url_is_safe_scheme(url) || url.len >= UNFURL_MAX_URL_BYTES) {
        app_notice(state, "Blocked unsafe link scheme.");
        return;
    }
    if (rich_url_is_idn_or_punycode(url)) {
        app_notice(state, "Opening internationalized domain (verify spelling carefully).");
    }
    char buf[UNFURL_MAX_URL_BYTES];
    memcpy(buf, url.ptr, url.len);
    buf[url.len] = '\0';
    if (!SDL_OpenURL(buf)) {
        app_notice(state, "Could not open link in browser.");
    }
}

void app_copy_code_block(AppState *state, StrSlice code) {
    if (code.len == 0) {
        return;
    }
    char *copy = malloc(code.len + 1u);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, code.ptr, code.len);
    copy[code.len] = '\0';
    if (SDL_SetClipboardText(copy)) {
        app_notice(state, "Copied code block to clipboard.");
    } else {
        app_notice(state, "Could not copy code to clipboard.");
    }
    free(copy);
}

const AppUnfurlEntry *app_unfurl_lookup(const AppState *state, StrSlice url) {
    if (state->unfurl_cache == NULL || url.len == 0 || url.len >= UNFURL_MAX_URL_BYTES) {
        return NULL;
    }
    for (size_t i = 0; i < APP_UNFURL_CACHE_CAP; i++) {
        if (state->unfurl_cache[i].status != UNFURL_ENTRY_EMPTY &&
            str_equals(str_from_cstr(state->unfurl_cache[i].url), url)) {
            return &state->unfurl_cache[i];
        }
    }
    return NULL;
}

void app_unfurl_request(AppState *state, StrSlice url) {
    if (!state->prefs.link_unfurling || state->unfurl_cache == NULL ||
        url.len == 0 || url.len >= UNFURL_MAX_URL_BYTES) {
        return;
    }
    if (app_unfurl_lookup(state, url) != NULL) {
        return;  // Already cached or in flight.
    }
    if (state->unfurl_worker == NULL) {
        if (unfurl_worker_start(state->wake_fn, state->wake_userdata, &state->unfurl_worker) != ERR_OK) {
            return;
        }
    }
    AppUnfurlEntry *slot = &state->unfurl_cache[state->unfurl_cache_next % APP_UNFURL_CACHE_CAP];
    state->unfurl_cache_next++;
    memset(slot, 0, sizeof(*slot));
    slot->status = UNFURL_ENTRY_PENDING;
    memcpy(slot->url, url.ptr, url.len);
    slot->url[url.len] = '\0';
    if (!unfurl_worker_submit(state->unfurl_worker, url)) {
        slot->status = UNFURL_ENTRY_FAILED;
    }
}

void app_unfurl_drain(AppState *state) {
    if (state->unfurl_worker == NULL || state->unfurl_cache == NULL) {
        return;
    }
    UnfurlResult res;
    while (unfurl_worker_poll(state->unfurl_worker, &res)) {
        for (size_t i = 0; i < APP_UNFURL_CACHE_CAP; i++) {
            if (state->unfurl_cache[i].status == UNFURL_ENTRY_PENDING &&
                strcmp(state->unfurl_cache[i].url, res.url) == 0) {
                if (res.status == ERR_OK && res.meta.has_metadata) {
                    state->unfurl_cache[i].status = UNFURL_ENTRY_READY;
                    state->unfurl_cache[i].meta = res.meta;
                    mw_invalidate_heights(&state->window);
                    state->needs_redraw = true;
                } else {
                    state->unfurl_cache[i].status = UNFURL_ENTRY_FAILED;
                }
                break;
            }
        }
    }
}

void app_unfurl_scan_window(AppState *state) {
    if (!state->prefs.link_unfurling) {
        return;
    }
    for (size_t i = 0; i < state->window.count; i++) {
        const ChatMessage *m = &state->window.items[i];
        if (m->is_deleted || m->body_slice.len == 0) {
            continue;
        }
        StrSlice url = {0};
        if (rich_text_first_url(mw_msg_body(&state->window, m), &url)) {
            app_unfurl_request(state, url);
        }
    }
}
