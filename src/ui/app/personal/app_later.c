#include "ui/app/personal/app_productivity_internal.h"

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

static void app_prod_b_toggle_saved(AppState *state, uint64_t message_id) {
    AppProdB *b = state->prod.b;
    BookmarkItem *existing = bookmarks_find(&b->bookmarks, state->active_channel_id, message_id);
    if (existing != NULL && existing->status != BOOKMARK_IN_PROGRESS) {
        existing->status = BOOKMARK_IN_PROGRESS;
        app_prod_b_persist_bookmark(state, existing);
        app_prod_b_push_personal_sync(state);
        app_notice(state, "Moved back to Later.");
    } else {
        bookmarks_remove(&b->bookmarks, state->active_channel_id, message_id);
        if (state->store != NULL) {
            store_delete_bookmark(state->store, message_id);
        }
        app_prod_b_push_personal_sync(state);
        app_notice(state, "Removed from Later.");
    }
    state->needs_redraw = true;
}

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
        app_prod_b_toggle_saved(state, msg->id);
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
