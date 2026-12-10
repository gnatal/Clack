// Part 14B controller: Saved Items ("Later"), Reminders, Scheduled Messages,
// Quote/Forward, Code/Text Snippets, and Opt-In Message Translation.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/endian.h"
#include "core/log.h"
#include "crypto/crypto.h"
#include "db/store.h"
#include "ui/app_internal.h"

#define APP_PROD_B_MSG_ID_BITS ((1ull << 48) - 1ull)

static void app_prod_b_wake(void *userdata) {
    AppState *state = userdata;
    if (state != NULL && state->wake_fn != NULL) {
        state->wake_fn(state->wake_userdata);
    }
}

static int64_t app_prod_b_wall_ms(void) {
    SDL_Time now = 0;
    if (!SDL_GetCurrentTime(&now)) {
        return 0;
    }
    return (int64_t)(now / 1000000);
}

static uint64_t app_prod_b_random_id(void) {
    uint8_t buf[8] = {0};
    crypto_random_bytes(buf, sizeof(buf));
    uint64_t id = clack_read_u64_le(buf) & APP_PROD_B_MSG_ID_BITS;
    return (id == 0u) ? 1u : id;
}

static void app_prod_b_copy_cstr(char *dst, size_t cap, StrSlice src) {
    if (cap == 0) {
        return;
    }
    size_t n = (src.len < cap) ? src.len : (cap - 1u);
    if (n > 0 && src.ptr != NULL) {
        memcpy(dst, src.ptr, n);
    }
    dst[n] = '\0';
}

static void app_prod_b_copy_single_line(char *dst, size_t cap, StrSlice src) {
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

static const ChatMessage *app_prod_b_row(const AppState *state, uint32_t row) {
    if (state == NULL || row >= state->window.count) {
        return NULL;
    }
    const ChatMessage *msg = &state->window.items[row];
    return (msg->id != 0 && !mw_id_is_pending(msg->id)) ? msg : NULL;
}

static void app_prod_b_invalidate_msg_height(AppState *state, uint64_t message_id) {
    int64_t idx = mw_find(&state->window, message_id);
    if (idx >= 0 && (size_t)idx < state->window.count) {
        state->window.items[idx].height = 0.0f;
        state->window.items[idx].height_width = 0.0f;
    }
}

static ErrCode app_prod_b_send_text_direct(AppState *state, const DirChannel *channel, StrSlice text) {
    if (channel->dm_peer_id != 0) {
        uint64_t nonce = ++state->next_client_nonce;
        return app_e2ee_send_dm_text(state, channel, nonce, text);
    }
    uint64_t nonce = ++state->next_client_nonce;
    return app_group_send_text(state, channel, nonce, text);
}

// ===========================================================================
// Lifecycle & DB restore
// ===========================================================================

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
    translate_worker_stop(&b->translate_worker);
    for (size_t i = 0; i < APP_SNIPPET_CACHE_CAP; i++) {
        free(b->snippet_cache[i].text);
        b->snippet_cache[i].text = NULL;
    }
    for (size_t i = 0; i < APP_TRANSLATE_CACHE_CAP; i++) {
        free(b->translations[i].text);
        b->translations[i].text = NULL;
    }
    free(b);
    state->prod.b = NULL;
}

void app_prod_b_on_stored_bookmark(const DbBookmark *db_b, void *userdata) {
    AppState *state = userdata;
    if (state == NULL || state->prod.b == NULL || db_b == NULL) {
        return;
    }
    BookmarkItem item = {
        .channel_id = db_b->channel_id,
        .message_id = db_b->message_id,
        .author_id = db_b->author_id,
        .saved_at_ms = db_b->saved_at_ms,
        .status = (db_b->status <= BOOKMARK_ARCHIVED) ? (BookmarkStatus)db_b->status : BOOKMARK_IN_PROGRESS,
    };
    app_prod_b_copy_cstr(item.preview, sizeof(item.preview), str_from_cstr(db_b->preview));
    bookmarks_upsert(&state->prod.b->bookmarks, &item);
}

void app_prod_b_on_stored_reminder(const DbReminder *db_r, void *userdata) {
    AppState *state = userdata;
    if (state == NULL || state->prod.b == NULL || db_r == NULL) {
        return;
    }
    ReminderItem item = {
        .id = db_r->id,
        .channel_id = db_r->channel_id,
        .message_id = db_r->message_id,
        .fire_at_ms = db_r->remind_at_ms,
        .created_at_ms = db_r->created_at_ms,
        .status = (db_r->state == 1u) ? REMINDER_COMPLETED : REMINDER_PENDING,
    };
    app_prod_b_copy_cstr(item.text, sizeof(item.text), str_from_cstr(db_r->text));
    reminders_upsert(&state->prod.b->reminders, &item);
    if (item.id >= state->prod.b->next_local_reminder_id) {
        state->prod.b->next_local_reminder_id = item.id + 1u;
    }
}

void app_prod_b_on_stored_scheduled(const DbScheduledDraft *d, void *userdata) {
    AppState *state = userdata;
    if (state == NULL || state->prod.b == NULL || d == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (b->scheduled_count >= APP_MAX_SCHEDULED) {
        return;
    }
    AppScheduledEntry *e = &b->scheduled[b->scheduled_count++];
    memset(e, 0, sizeof(*e));
    e->scheduled_id = d->scheduled_id;
    e->channel_id = d->channel_id;
    e->deliver_at_ms = d->deliver_at_ms;
    app_prod_b_copy_cstr(e->preview, sizeof(e->preview), str_make(d->body, d->body_len));
    e->preview_len = strlen(e->preview);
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

// ===========================================================================
// Personal Encrypted Sync (Later + Reminders)
// ===========================================================================

static void app_prod_b_persist_bookmark(AppState *state, const BookmarkItem *item) {
    if (state->store == NULL || item == NULL) {
        return;
    }
    DbBookmark d = {
        .message_id = item->message_id,
        .channel_id = item->channel_id,
        .author_id = item->author_id,
        .saved_at_ms = item->saved_at_ms,
        .due_at_ms = 0,
        .status = (uint8_t)item->status,
    };
    app_prod_b_copy_cstr(d.preview, sizeof(d.preview), str_from_cstr(item->preview));
    store_upsert_bookmark(state->store, &d);
}

static void app_prod_b_persist_reminder(AppState *state, const ReminderItem *item) {
    if (state->store == NULL || item == NULL) {
        return;
    }
    DbReminder d = {
        .id = item->id,
        .channel_id = item->channel_id,
        .message_id = item->message_id,
        .remind_at_ms = item->fire_at_ms,
        .created_at_ms = item->created_at_ms,
        .state = (item->status == REMINDER_COMPLETED) ? 1u : 0u,
    };
    app_prod_b_copy_cstr(d.text, sizeof(d.text), str_from_cstr(item->text));
    store_upsert_reminder(state->store, &d);
}

static void app_prod_b_push_personal_sync(AppState *state) {
    AppProdB *b = state->prod.b;
    if (b == NULL) {
        return;
    }
    b->personal_sync_version++;
    if (state->store != NULL) {
        store_set_personal_sync_version(state->store, b->personal_sync_version);
    }
    if (!state->e2ee.has_identity || state->self_user_id == 0 ||
        state->conn_status != CONN_STATUS_ONLINE) {
        return;
    }
    uint8_t *plain = malloc(PERSONAL_SYNC_MAX_PLAIN_BYTES);
    uint8_t *sealed = malloc(PROTO_MAX_BOOKMARK_BLOB_BYTES);
    if (plain == NULL || sealed == NULL) {
        free(plain);
        free(sealed);
        return;
    }
    size_t plain_len = 0;
    size_t sealed_len = 0;
    ErrCode err = personal_sync_encode(&b->bookmarks, &b->reminders, plain,
                                       PERSONAL_SYNC_MAX_PLAIN_BYTES, &plain_len);
    if (err == ERR_OK) {
        err = e2ee_personal_seal(&state->e2ee.identity, state->self_user_id,
                                 b->personal_sync_version, bytes_make(plain, plain_len),
                                 sealed, PROTO_MAX_BOOKMARK_BLOB_BYTES, &sealed_len);
    }
    if (err == ERR_OK) {
        NetCommand cmd = {0};
        err = net_command_make_bookmark_sync(b->personal_sync_version,
                                             bytes_make(sealed, sealed_len), &cmd);
        if (err == ERR_OK) {
            app_send_command(state, &cmd);
        }
    }
    crypto_wipe(plain, PERSONAL_SYNC_MAX_PLAIN_BYTES);
    free(plain);
    free(sealed);
}

static void app_prod_b_on_bookmark_sync(AppState *state, const NetEvent *evt) {
    AppProdB *b = state->prod.b;
    if (b == NULL || !state->e2ee.has_identity || state->self_user_id == 0) {
        return;
    }
    uint64_t ver = evt->data.bookmark_sync.version;
    if (ver == 0 || ver <= b->personal_sync_version ||
        evt->data.bookmark_sync.blob == NULL || evt->data.bookmark_sync.blob_len == 0) {
        return;
    }
    uint8_t *plain = malloc(PERSONAL_SYNC_MAX_PLAIN_BYTES);
    if (plain == NULL) {
        return;
    }
    size_t plain_len = 0;
    ErrCode err = e2ee_personal_open(&state->e2ee.identity, state->self_user_id, ver,
                                     bytes_make(evt->data.bookmark_sync.blob,
                                                evt->data.bookmark_sync.blob_len),
                                     plain, PERSONAL_SYNC_MAX_PLAIN_BYTES, &plain_len);
    if (err == ERR_OK) {
        BookmarkTable decoded_bm = {0};
        ReminderTable decoded_rem = {0};
        err = personal_sync_decode(bytes_make(plain, plain_len), &decoded_bm, &decoded_rem);
        if (err == ERR_OK) {
            b->bookmarks = decoded_bm;
            b->reminders = decoded_rem;
            b->personal_sync_version = ver;
            if (state->store != NULL) {
                store_clear_bookmarks(state->store);
                store_clear_reminders(state->store);
                for (uint32_t i = 0; i < b->bookmarks.count; i++) {
                    app_prod_b_persist_bookmark(state, &b->bookmarks.items[i]);
                }
                for (uint32_t i = 0; i < b->reminders.count; i++) {
                    app_prod_b_persist_reminder(state, &b->reminders.items[i]);
                }
                store_set_personal_sync_version(state->store, ver);
            }
            state->needs_redraw = true;
        }
    } else {
        LOG_WARN("personal sync open failed (ver %llu): %s",
                 (unsigned long long)ver, err_str(err));
    }
    crypto_wipe(plain, PERSONAL_SYNC_MAX_PLAIN_BYTES);
    free(plain);
}

// ===========================================================================
// Later (Saved Items / Bookmarks)
// ===========================================================================

void app_prod_save_later(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ChatMessage *msg = app_prod_b_row(state, row);
    if (msg == NULL || msg->is_deleted) {
        return;
    }
    AppProdB *b = state->prod.b;
    b->msg_menu_message_id = 0;
    if (bookmarks_contains(&b->bookmarks, state->active_channel_id, msg->id)) {
        BookmarkItem *existing = bookmarks_find(&b->bookmarks, state->active_channel_id, msg->id);
        if (existing != NULL && existing->status != BOOKMARK_IN_PROGRESS) {
            existing->status = BOOKMARK_IN_PROGRESS;
            app_prod_b_persist_bookmark(state, existing);
            app_prod_b_push_personal_sync(state);
            app_notice(state, "Moved back to Later.");
        } else {
            bookmarks_remove(&b->bookmarks, state->active_channel_id, msg->id);
            if (state->store != NULL) {
                store_delete_bookmark(state->store, msg->id);
            }
            app_prod_b_push_personal_sync(state);
            app_notice(state, "Removed from Later.");
        }
        state->needs_redraw = true;
        return;
    }
    BookmarkItem item = {
        .channel_id = state->active_channel_id,
        .message_id = msg->id,
        .author_id = msg->author_id,
        .saved_at_ms = app_prod_b_wall_ms(),
        .status = BOOKMARK_IN_PROGRESS,
    };
    app_prod_b_copy_single_line(item.preview, sizeof(item.preview),
                                mw_msg_body(&state->window, msg));
    if (item.preview[0] == '\0' && msg->has_attachment) {
        app_prod_b_copy_single_line(item.preview, sizeof(item.preview),
                                    str_from_cstr(msg->attachment.name));
    }
    if (!bookmarks_upsert(&b->bookmarks, &item)) {
        app_notice(state, "Later list is full (%u items).", (unsigned)BOOKMARKS_MAX_COUNT);
        return;
    }
    app_prod_b_persist_bookmark(state, &item);
    app_prod_b_push_personal_sync(state);
    app_notice(state, "Saved for later.");
    state->needs_redraw = true;
}

void app_prod_bookmark_set_status(AppState *state, uint32_t index, BookmarkStatus status) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->bookmarks.count) {
        return;
    }
    BookmarkItem *item = &b->bookmarks.items[index];
    item->status = status;
    app_prod_b_persist_bookmark(state, item);
    app_prod_b_push_personal_sync(state);
    state->needs_redraw = true;
}

void app_prod_bookmark_remove(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->bookmarks.count) {
        return;
    }
    uint64_t ch = b->bookmarks.items[index].channel_id;
    uint64_t mid = b->bookmarks.items[index].message_id;
    bookmarks_remove(&b->bookmarks, ch, mid);
    if (state->store != NULL) {
        store_delete_bookmark(state->store, mid);
    }
    app_prod_b_push_personal_sync(state);
    state->needs_redraw = true;
}

void app_prod_bookmark_jump(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->bookmarks.count) {
        return;
    }
    uint64_t ch = b->bookmarks.items[index].channel_id;
    uint64_t mid = b->bookmarks.items[index].message_id;
    b->is_later_view_open = false;
    app_jump_to_message(state, ch, mid);
}

void app_prod_open_later_view(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    b->is_later_view_open = !b->is_later_view_open;
    if (b->is_later_view_open) {
        b->is_scheduled_view_open = false;
        state->threads_view.is_active = false;
    }
    state->needs_redraw = true;
}

void app_prod_set_later_tab(AppState *state, BookmarkStatus status) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    state->prod.b->later_tab = status;
    state->needs_redraw = true;
}

// ===========================================================================
// Reminders (/remind, presets, low-power timer, due banner)
// ===========================================================================

static void app_prod_b_add_reminder(AppState *state, uint64_t channel_id, uint64_t message_id,
                                    int64_t fire_at_ms, StrSlice text) {
    AppProdB *b = state->prod.b;
    if (b == NULL) {
        return;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    if (fire_at_ms <= now_wall || fire_at_ms - now_wall > REMINDER_MAX_AHEAD_MS) {
        app_notice(state, "Reminder time must be between now and 366 days ahead.");
        return;
    }
    ReminderItem item = {
        .id = app_prod_b_random_id(),
        .channel_id = channel_id,
        .message_id = message_id,
        .fire_at_ms = fire_at_ms,
        .created_at_ms = now_wall,
        .status = REMINDER_PENDING,
    };
    app_prod_b_copy_single_line(item.text, sizeof(item.text), text);
    if (item.text[0] == '\0') {
        snprintf(item.text, sizeof(item.text), "Message reminder");
    }
    if (!reminders_upsert(&b->reminders, &item)) {
        app_notice(state, "Too many active reminders (max %u).", (unsigned)REMINDERS_MAX_COUNT);
        return;
    }
    app_prod_b_persist_reminder(state, &item);
    app_prod_b_push_personal_sync(state);
    app_notice(state, "Reminder set: \"%s\"", item.text);
    state->needs_redraw = true;
}

bool app_prod_try_remind_command(AppState *state, StrSlice text) {
    if (state == NULL || state->prod.b == NULL || !reminder_is_command(text)) {
        return false;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    ReminderParsed parsed = {0};
    if (!reminder_parse_command(text, now_wall, &parsed)) {
        app_notice(state, "Usage: /remind me in 20m|in 1h|tomorrow at 9am <text>");
        return true;
    }
    app_prod_b_add_reminder(state, state->active_channel_id, 0u, parsed.fire_at_ms, parsed.text);
    input_edit_clear(&state->input);
    app_draft_save_active(state);
    return true;
}

void app_prod_open_remind_modal(AppState *state, uint32_t row) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ChatMessage *msg = app_prod_b_row(state, row);
    if (msg == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    b->msg_menu_message_id = 0;
    b->remind_channel_id = state->active_channel_id;
    b->remind_message_id = msg->id;
    app_prod_b_copy_single_line(b->remind_preview, sizeof(b->remind_preview),
                                mw_msg_body(&state->window, msg));
    if (b->remind_preview[0] == '\0' && msg->has_attachment) {
        app_prod_b_copy_single_line(b->remind_preview, sizeof(b->remind_preview),
                                    str_from_cstr(msg->attachment.name));
    }
    state->modal = MODAL_REMIND;
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

void app_prod_remind_preset(AppState *state, uint32_t preset_index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    int64_t now_wall = app_prod_b_wall_ms();
    int64_t fire_ms = 0;
    switch (preset_index) {
    case 0: fire_ms = now_wall + 20ll * 60ll * 1000ll; break;
    case 1: fire_ms = now_wall + 60ll * 60ll * 1000ll; break;
    case 2: fire_ms = now_wall + 3ll * 60ll * 60ll * 1000ll; break;
    case 3: fire_ms = reminder_tomorrow_9am_ms(now_wall); break;
    default: return;
    }
    app_prod_b_add_reminder(state, b->remind_channel_id, b->remind_message_id,
                            fire_ms, str_from_cstr(b->remind_preview));
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
}

void app_prod_remind_submit_custom(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    StrSlice spec = input_edit_trimmed(&state->modal_inputs[0]);
    int64_t now_wall = app_prod_b_wall_ms();
    int64_t fire_ms = 0;
    StrSlice rest = {0};
    if (!reminder_parse_time(spec, now_wall, &fire_ms, &rest)) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Try 'in 20m', 'tomorrow at 9am', or 'YYYY-MM-DD HH:MM'.");
        state->needs_redraw = true;
        return;
    }
    StrSlice label = (rest.len > 0) ? rest : str_from_cstr(b->remind_preview);
    app_prod_b_add_reminder(state, b->remind_channel_id, b->remind_message_id, fire_ms, label);
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
}

int64_t app_prod_b_next_reminder_deadline_ms(const AppState *state, int64_t now_mono_ms) {
    if (state == NULL || state->prod.b == NULL) {
        return -1;
    }
    int64_t fire_wall = reminders_next_fire_wall_ms(&state->prod.b->reminders);
    if (fire_wall <= 0) {
        return -1;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    if (now_wall <= 0 || fire_wall <= now_wall) {
        return now_mono_ms;
    }
    int64_t delta = fire_wall - now_wall;
    if (delta > 60000ll) {
        delta = 60000ll;  // Re-evaluate minute boundary smoothly without busy-waiting.
    }
    return now_mono_ms + delta;
}

void app_prod_b_check_reminders(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    int64_t now_wall = app_prod_b_wall_ms();
    if (now_wall <= 0) {
        return;
    }
    if (reminders_check_due(&b->reminders, now_wall) > 0u) {
        if (b->active_due_reminder_id == 0) {
            for (uint32_t i = 0; i < b->reminders.count; i++) {
                if (b->reminders.items[i].status == REMINDER_DUE) {
                    b->active_due_reminder_id = b->reminders.items[i].id;
                    break;
                }
            }
        }
        state->needs_redraw = true;
    }
}

static void app_prod_b_pick_next_due(AppProdB *b) {
    b->active_due_reminder_id = 0;
    for (uint32_t i = 0; i < b->reminders.count; i++) {
        if (b->reminders.items[i].status == REMINDER_DUE) {
            b->active_due_reminder_id = b->reminders.items[i].id;
            return;
        }
    }
}

void app_prod_reminder_snooze(AppState *state, uint32_t snooze_mins) {
    if (state == NULL || state->prod.b == NULL || snooze_mins == 0) {
        return;
    }
    AppProdB *b = state->prod.b;
    uint64_t id = b->active_due_reminder_id;
    if (id == 0) {
        return;
    }
    int64_t next_wall = app_prod_b_wall_ms() + (int64_t)snooze_mins * 60ll * 1000ll;
    if (reminders_snooze(&b->reminders, id, next_wall)) {
        const ReminderItem *r = reminders_find_const(&b->reminders, id);
        if (r != NULL) {
            app_prod_b_persist_reminder(state, r);
        }
        app_prod_b_push_personal_sync(state);
        app_prod_b_pick_next_due(b);
        app_notice(state, "Snoozed for %u minutes.", (unsigned)snooze_mins);
        state->needs_redraw = true;
    }
}

void app_prod_reminder_complete(AppState *state, uint32_t index_or_active) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    uint64_t id = (index_or_active == UINT32_MAX)
                      ? b->active_due_reminder_id
                      : (index_or_active < b->reminders.count ? b->reminders.items[index_or_active].id : 0u);
    if (id == 0) {
        return;
    }
    if (reminders_complete(&b->reminders, id)) {
        const ReminderItem *r = reminders_find_const(&b->reminders, id);
        if (r != NULL) {
            app_prod_b_persist_reminder(state, r);
        }
        app_prod_b_push_personal_sync(state);
        if (id == b->active_due_reminder_id) {
            app_prod_b_pick_next_due(b);
        }
        state->needs_redraw = true;
    }
}

void app_prod_reminder_remove(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->reminders.count) {
        return;
    }
    uint64_t id = b->reminders.items[index].id;
    reminders_remove(&b->reminders, id);
    if (state->store != NULL) {
        store_delete_reminder(state->store, id);
    }
    app_prod_b_push_personal_sync(state);
    if (id == b->active_due_reminder_id) {
        app_prod_b_pick_next_due(b);
    }
    state->needs_redraw = true;
}

void app_prod_reminder_jump(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    const ReminderItem *r = reminders_find_const(&state->prod.b->reminders,
                                                 state->prod.b->active_due_reminder_id);
    if (r == NULL || r->channel_id == 0) {
        return;
    }
    if (r->message_id != 0) {
        app_jump_to_message(state, r->channel_id, r->message_id);
    } else {
        app_switch_channel(state, r->channel_id);
    }
}

// ===========================================================================
// Scheduled Messages ("Send Later")
// ===========================================================================

void app_prod_toggle_send_later_menu(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    state->prod.b->is_send_later_menu_open = !state->prod.b->is_send_later_menu_open;
    state->needs_redraw = true;
}

static bool app_prod_b_schedule_send(AppState *state, int64_t deliver_at_ms) {
    AppProdB *b = state->prod.b;
    const DirChannel *channel = app_active_channel(state);
    if (b == NULL || channel == NULL) {
        return false;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_notice(state, "Connect to schedule a message.");
        return false;
    }
    StrSlice text = input_edit_trimmed(&state->input);
    if (text.len == 0) {
        app_notice(state, "Type a message before scheduling.");
        return false;
    }
    if (text.len > DB_SCHEDULED_BODY_MAX) {
        app_notice(state, "Scheduled messages are limited to %u bytes.",
                   (unsigned)DB_SCHEDULED_BODY_MAX);
        return false;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    if (deliver_at_ms <= now_wall || deliver_at_ms - now_wall > PROTO_MAX_SCHEDULED_AHEAD_MS) {
        app_notice(state, "Delivery time must be in the future (up to 366 days).");
        return false;
    }
    uint8_t *env = malloc(SK_MAX_ENVELOPE_BYTES);
    if (env == NULL) {
        app_notice(state, "Out of memory.");
        return false;
    }
    size_t env_len = 0;
    ErrCode err = (channel->dm_peer_id != 0)
                      ? app_e2ee_seal_dm_text(state, channel, text, env, SK_MAX_ENVELOPE_BYTES, &env_len)
                      : app_group_seal_text(state, channel, text, env, SK_MAX_ENVELOPE_BYTES, &env_len);
    if (err != ERR_OK) {
        free(env);
        if (channel->dm_peer_id == 0) {
            app_notice(state, "Could not encrypt scheduled message (%s).", err_str(err));
        }
        return false;
    }
    NetCommand cmd = {0};
    err = net_command_make_scheduled_create(channel->id, deliver_at_ms, 0u, false,
                                            bytes_make(env, env_len), &cmd);
    free(env);
    if (err != ERR_OK) {
        app_notice(state, "Could not schedule message (%s).", err_str(err));
        return false;
    }
    b->pending_sched_channel_id = channel->id;
    b->pending_sched_deliver_ms = deliver_at_ms;
    app_prod_b_copy_cstr(b->pending_sched_body, sizeof(b->pending_sched_body), text);
    b->pending_sched_body_len = strlen(b->pending_sched_body);
    app_send_command(state, &cmd);

    input_edit_clear(&state->input);
    app_draft_save_active(state);
    b->is_send_later_menu_open = false;
    app_notice(state, "Message scheduled.");
    state->needs_redraw = true;
    return true;
}

void app_prod_schedule_preset(AppState *state, uint32_t preset_index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    int64_t now_wall = app_prod_b_wall_ms();
    int64_t deliver_ms = 0;
    switch (preset_index) {
    case 0: deliver_ms = now_wall + 30ll * 60ll * 1000ll; break;
    case 1: deliver_ms = now_wall + 60ll * 60ll * 1000ll; break;
    case 2: deliver_ms = reminder_tomorrow_9am_ms(now_wall); break;
    case 3:
        app_prod_open_schedule_custom(state);
        return;
    default: return;
    }
    app_prod_b_schedule_send(state, deliver_ms);
}

void app_prod_open_schedule_custom(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    state->prod.b->is_send_later_menu_open = false;
    state->modal = MODAL_SCHEDULE_CUSTOM;
    for (size_t i = 0; i < APP_MODAL_MAX_FIELDS; i++) {
        input_edit_clear(&state->modal_inputs[i]);
    }
    state->modal_focus = 0;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

void app_prod_schedule_submit_custom(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    StrSlice spec = input_edit_trimmed(&state->modal_inputs[0]);
    int64_t now_wall = app_prod_b_wall_ms();
    int64_t deliver_ms = 0;
    StrSlice rest = {0};
    if (!reminder_parse_time(spec, now_wall, &deliver_ms, &rest) || rest.len > 0) {
        snprintf(state->modal_error, sizeof(state->modal_error),
                 "Enter 'in 30m', 'tomorrow at 9am', or 'YYYY-MM-DD HH:MM'.");
        state->needs_redraw = true;
        return;
    }
    if (app_prod_b_schedule_send(state, deliver_ms)) {
        state->modal = MODAL_NONE;
        state->modal_error[0] = '\0';
    } else {
        snprintf(state->modal_error, sizeof(state->modal_error), "%s", state->notice);
    }
}

void app_prod_open_scheduled_view(AppState *state) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    b->is_scheduled_view_open = !b->is_scheduled_view_open;
    if (b->is_scheduled_view_open) {
        b->is_later_view_open = false;
        state->threads_view.is_active = false;
        if (state->conn_status == CONN_STATUS_ONLINE) {
            NetCommand cmd = {0};
            cmd.type = NET_CMD_SCHEDULED_LIST;
            app_send_command(state, &cmd);
        }
    }
    state->needs_redraw = true;
}

static void app_prod_b_remove_scheduled_idx(AppState *state, size_t idx) {
    AppProdB *b = state->prod.b;
    if (b == NULL || idx >= b->scheduled_count) {
        return;
    }
    uint64_t id = b->scheduled[idx].scheduled_id;
    for (size_t i = idx; i + 1 < b->scheduled_count; i++) {
        b->scheduled[i] = b->scheduled[i + 1];
    }
    b->scheduled_count--;
    if (state->store != NULL && id != 0) {
        store_delete_scheduled_draft(state->store, id);
    }
}

void app_prod_scheduled_cancel(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->scheduled_count) {
        return;
    }
    uint64_t id = b->scheduled[index].scheduled_id;
    if (state->conn_status == CONN_STATUS_ONLINE) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_SCHEDULED_CANCEL;
        cmd.data.scheduled_cancel.scheduled_id = id;
        app_send_command(state, &cmd);
    }
    app_prod_b_remove_scheduled_idx(state, index);
    app_notice(state, "Scheduled message cancelled.");
    state->needs_redraw = true;
}

void app_prod_scheduled_edit(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->scheduled_count) {
        return;
    }
    uint64_t ch_id = b->scheduled[index].channel_id;
    char body[4096 + 1];
    size_t body_len = b->scheduled[index].preview_len;
    memcpy(body, b->scheduled[index].preview, body_len + 1u);
    app_prod_scheduled_cancel(state, index);
    b->is_scheduled_view_open = false;
    app_switch_channel(state, ch_id);
    input_edit_clear(&state->input);
    input_edit_insert(&state->input, str_make(body, body_len));
    app_draft_save_active(state);
    state->needs_redraw = true;
}

void app_prod_scheduled_send_now(AppState *state, uint32_t index) {
    if (state == NULL || state->prod.b == NULL) {
        return;
    }
    AppProdB *b = state->prod.b;
    if (index >= b->scheduled_count) {
        return;
    }
    const DirChannel *ch = dir_find_channel(&state->dir, b->scheduled[index].channel_id);
    if (ch == NULL || b->scheduled[index].preview_len == 0) {
        app_notice(state, "Cannot send now without local preview text.");
        return;
    }
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_notice(state, "Not connected.");
        return;
    }
    ErrCode err = app_prod_b_send_text_direct(state, ch,
                                              str_make(b->scheduled[index].preview,
                                                       b->scheduled[index].preview_len));
    if (err == ERR_OK) {
        app_prod_scheduled_cancel(state, index);
        app_notice(state, "Sent scheduled message now.");
    } else {
        app_notice(state, "Could not send message (%s).", err_str(err));
    }
    state->needs_redraw = true;
}

static void app_prod_b_on_scheduled_item(AppState *state, const NetEvent *evt) {
    AppProdB *b = state->prod.b;
    if (b == NULL) {
        return;
    }
    uint64_t id = evt->data.scheduled_item.scheduled_id;
    ProtoScheduledStatus st = evt->data.scheduled_item.status;
    size_t found = b->scheduled_count;
    for (size_t i = 0; i < b->scheduled_count; i++) {
        if (b->scheduled[i].scheduled_id == id) {
            found = i;
            break;
        }
    }
    if (st != PROTO_SCHED_PENDING) {
        if (found < b->scheduled_count) {
            app_prod_b_remove_scheduled_idx(state, found);
        }
        state->needs_redraw = true;
        return;
    }
    if (found == b->scheduled_count) {
        if (b->scheduled_count >= APP_MAX_SCHEDULED) {
            return;
        }
        found = b->scheduled_count++;
        memset(&b->scheduled[found], 0, sizeof(b->scheduled[found]));
        b->scheduled[found].scheduled_id = id;
    }
    AppScheduledEntry *e = &b->scheduled[found];
    e->channel_id = evt->data.scheduled_item.channel_id;
    e->deliver_at_ms = evt->data.scheduled_item.deliver_at_ms;
    e->is_delivered = false;
    if (e->preview_len == 0 && b->pending_sched_channel_id == e->channel_id &&
        b->pending_sched_deliver_ms == e->deliver_at_ms && b->pending_sched_body_len > 0) {
        memcpy(e->preview, b->pending_sched_body, b->pending_sched_body_len + 1u);
        e->preview_len = b->pending_sched_body_len;
        b->pending_sched_channel_id = 0;
        b->pending_sched_deliver_ms = 0;
        b->pending_sched_body_len = 0;
        if (state->store != NULL) {
            DbScheduledDraft draft = {
                .scheduled_id = e->scheduled_id,
                .channel_id = e->channel_id,
                .deliver_at_ms = e->deliver_at_ms,
                .body_len = e->preview_len,
            };
            memcpy(draft.body, e->preview, e->preview_len + 1u);
            store_upsert_scheduled_draft(state->store, &draft);
        }
    }
    state->needs_redraw = true;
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

// ===========================================================================
// Quote & Forward
// ===========================================================================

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
    if (b->forward_has_att) {
        // Re-read the cached plaintext attachment off-thread and re-encrypt for target channel.
        b->forward_pending_target_channel_id = target->id;
        MediaJob job = {0};
        job.type = MEDIA_JOB_READ;
        memcpy(job.sha256, b->forward_att.sha256, ATTACH_SHA256_BYTES);
        job.size = b->forward_att.size;
        if (app_media_submit_job(state, &job)) {
            state->modal = MODAL_NONE;
            app_notice(state, "Preparing attachment to forward to %s...", target->name);
            state->needs_redraw = true;
            return;
        }
        b->forward_pending_target_channel_id = 0;
    }
    char fwd_text[PROTO_MAX_TEXT_BYTES + 1];
    size_t flen = prod_format_forward(str_from_cstr(b->forward_source_chan),
                                      str_from_cstr(b->forward_author),
                                      str_make(b->forward_body, b->forward_body_len),
                                      b->forward_has_att ? str_from_cstr(b->forward_att.name)
                                                         : str_make("", 0),
                                      fwd_text, sizeof(fwd_text));
    ErrCode err = app_prod_b_send_text_direct(state, target, str_make(fwd_text, flen));
    state->modal = MODAL_NONE;
    if (err == ERR_OK) {
        app_notice(state, "Forwarded to %s.", target->name);
    } else if (target->dm_peer_id == 0) {
        app_notice(state, "Could not forward (%s).", err_str(err));
    }
    state->needs_redraw = true;
}

// ===========================================================================
// Snippets (Create, Upload, Cached Load, Syntax Card, Copy)
// ===========================================================================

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
        snprintf(state->modal_error, sizeof(state->modal_error), "Connect to share snippets.");
        state->needs_redraw = true;
        return;
    }
    StrSlice title = input_edit_trimmed(&state->modal_inputs[0]);
    StrSlice body = input_edit_text(&state->modal_inputs[1]);
    if (body.len == 0) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Snippet body cannot be empty.");
        state->needs_redraw = true;
        return;
    }
    char caption[256];
    size_t cap_len = 0;
    uint32_t lines = snippet_count_lines(body);
    ErrCode err = snippet_format_caption(b->snippet_lang, lines, title, caption,
                                         sizeof(caption), &cap_len);
    if (err != ERR_OK) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Invalid snippet title.");
        state->needs_redraw = true;
        return;
    }
    uint8_t *buf = bigbuf_alloc(body.len);
    if (buf == NULL) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Out of memory.");
        return;
    }
    memcpy(buf, body.ptr, body.len);
    uint32_t tok = ++state->next_stage_token;
    MediaJob job = {0};
    job.type = MEDIA_JOB_PREPARE_MEMORY;
    job.bytes = buf;
    job.size = body.len;
    job.encrypt_e2ee = true;
    job.channel_id = ch->id;
    job.stage_token = tok;
    snippet_make_filename(title, b->snippet_lang, job.path, sizeof(job.path));

    if (!app_media_submit_job(state, &job)) {
        snprintf(state->modal_error, sizeof(state->modal_error), "Worker queue busy; try again.");
        return;
    }
    b->pending_snippet_channel_id = ch->id;
    b->pending_snippet_stage_token = tok;
    app_prod_b_copy_cstr(b->pending_snippet_caption, sizeof(b->pending_snippet_caption),
                         str_make(caption, cap_len));
    state->modal = MODAL_NONE;
    state->modal_error[0] = '\0';
    state->needs_redraw = true;
}

static void app_prod_b_send_prepared_e2ee(AppState *state, const DirChannel *ch, StrSlice caption,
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
    if (!is_snippet && result->data.prepared.stage_token != 0xFFFFFFFFu) {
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
        char fwd_text[PROTO_MAX_TEXT_BYTES + 1];
        size_t flen = prod_format_forward(str_from_cstr(b->forward_source_chan),
                                          str_from_cstr(b->forward_author),
                                          str_make(b->forward_body, b->forward_body_len),
                                          str_from_cstr(result->data.prepared.attachment.name),
                                          fwd_text, sizeof(fwd_text));
        app_prod_b_send_prepared_e2ee(state, ch, str_make(fwd_text, flen),
                                      &result->data.prepared.attachment,
                                      &result->data.prepared.bytes);
    }
    return true;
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
    if (!msg->has_attachment) {
        return;
    }
    AppSnippetCacheEntry *e = app_prod_b_find_snippet_slot(state->prod.b,
                                                           msg->attachment.sha256, true);
    if (e != NULL) {
        e->is_expanded = !e->is_expanded;
        if (!e->is_loaded && !e->is_loading) {
            app_prod_snippet_request_load(state, msg->attachment.sha256, msg->attachment.size);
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
    if (!msg->has_attachment) {
        return;
    }
    const AppSnippetCacheEntry *e = app_prod_snippet_lookup(state, msg->attachment.sha256);
    if (e == NULL || !e->is_loaded || e->text == NULL) {
        app_notice(state, "Snippet is still loading.");
        return;
    }
    if (SDL_SetClipboardText(e->text)) {
        app_notice(state, "Snippet copied to clipboard.");
    } else {
        app_notice(state, "Could not copy snippet.");
    }
}

bool app_prod_b_on_media_read(AppState *state, MediaResult *result) {
    if (state == NULL || state->prod.b == NULL || result == NULL) {
        return false;
    }
    AppProdB *b = state->prod.b;
    // Check pending forwarded attachment re-encryption first.
    if (b->forward_pending_target_channel_id != 0 && b->forward_has_att &&
        attachment_sha_equal(b->forward_att.sha256, result->sha256)) {
        uint64_t target_ch_id = b->forward_pending_target_channel_id;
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
        job.channel_id = target_ch_id;
        job.stage_token = 0xFFFFFFFFu;
        app_prod_b_copy_cstr(job.path, sizeof(job.path), str_from_cstr(b->forward_att.name));
        if (!app_media_submit_job(state, &job)) {
            app_notice(state, "Worker busy; could not forward attachment.");
        }
        return true;
    }
    // Check snippet text load.
    AppSnippetCacheEntry *e = app_prod_b_find_snippet_slot(b, result->sha256, false);
    if (e == NULL || !e->is_loading) {
        return false;
    }
    e->is_loading = false;
    if (result->err != ERR_OK || result->data.read.bytes == NULL ||
        result->data.read.len > SNIPPET_MAX_BODY_BYTES ||
        !utf8_is_valid((const char *)result->data.read.bytes, result->data.read.len)) {
        e->has_failed = true;
        return true;
    }
    free(e->text);
    e->text = malloc(result->data.read.len + 1u);
    if (e->text == NULL) {
        e->has_failed = true;
        return true;
    }
    memcpy(e->text, result->data.read.bytes, result->data.read.len);
    e->text[result->data.read.len] = '\0';
    e->text_len = result->data.read.len;
    e->is_loaded = true;
    e->has_failed = false;
    for (size_t i = 0; i < state->window.count; i++) {
        if (state->window.items[i].has_attachment &&
            attachment_sha_equal(state->window.items[i].attachment.sha256, result->sha256)) {
            app_prod_b_invalidate_msg_height(state, state->window.items[i].id);
        }
    }
    state->needs_redraw = true;
    return true;
}

// ===========================================================================
// Opt-in Message Translation
// ===========================================================================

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
                res.text = NULL;  // Ownership moved into cache entry.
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
