#include <stdlib.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "ui/app/personal/app_productivity_internal.h"

void app_prod_b_persist_bookmark(AppState *state, const BookmarkItem *item) {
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

static uint8_t app_prod_b_reminder_state(ReminderStatus status) {
    switch (status) {
    case REMINDER_PENDING:
    case REMINDER_DUE:       return 0;
    case REMINDER_COMPLETED: return 1;
    case REMINDER_ARCHIVED:  return 2;
    }
    return 0;
}

void app_prod_b_persist_reminder(AppState *state, const ReminderItem *item) {
    if (state->store == NULL || item == NULL) {
        return;
    }
    DbReminder d = {
        .id = item->id,
        .channel_id = item->channel_id,
        .message_id = item->message_id,
        .remind_at_ms = item->fire_at_ms,
        .created_at_ms = item->created_at_ms,
        .state = app_prod_b_reminder_state(item->status),
    };
    app_prod_b_copy_cstr(d.text, sizeof(d.text), str_from_cstr(item->text));
    store_upsert_reminder(state->store, &d);
}

void app_prod_b_push_personal_sync(AppState *state) {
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

static void app_prod_b_store_personal_sync(AppState *state) {
    AppProdB *b = state->prod.b;
    if (state->store == NULL) {
        return;
    }
    store_clear_bookmarks(state->store);
    store_clear_reminders(state->store);
    for (uint32_t i = 0; i < b->bookmarks.count; i++) {
        app_prod_b_persist_bookmark(state, &b->bookmarks.items[i]);
    }
    for (uint32_t i = 0; i < b->reminders.count; i++) {
        app_prod_b_persist_reminder(state, &b->reminders.items[i]);
    }
    store_set_personal_sync_version(state->store, b->personal_sync_version);
}

static void app_prod_b_adopt_personal_sync(AppState *state, uint64_t version, ByteSlice plain) {
    AppProdB *b = state->prod.b;
    BookmarkTable bookmarks = {0};
    ReminderTable reminders = {0};
    if (personal_sync_decode(plain, &bookmarks, &reminders) != ERR_OK) {
        return;
    }
    b->bookmarks = bookmarks;
    b->reminders = reminders;
    b->personal_sync_version = version;
    app_prod_b_store_personal_sync(state);
    state->needs_redraw = true;
}

void app_prod_b_on_bookmark_sync(AppState *state, const NetEvent *evt) {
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
        app_prod_b_adopt_personal_sync(state, ver, bytes_make(plain, plain_len));
    } else {
        LOG_WARN("personal sync open failed (ver %llu): %s",
                 (unsigned long long)ver, err_str(err));
    }
    crypto_wipe(plain, PERSONAL_SYNC_MAX_PLAIN_BYTES);
    free(plain);
}
