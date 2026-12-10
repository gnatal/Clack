// Part 14A: pinned messages, unreads ("Mark unread", the "New messages"
// divider, All Unreads, unread cycling), typing indicators, opt-in read
// receipts and clack:// permalinks. Wiring layer: talks to the transport
// and the store; the pure logic lives in ui/pins, ui/unread, ui/typing,
// ui/receipts and ui/permalink.

#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "db/store.h"
#include "ui/app_internal.h"
#include "ui/unread.h"

static int64_t app_prod_now_ms(void) {
    return (int64_t)SDL_GetTicks();
}

static int64_t app_prod_wall_ms(void) {
    SDL_Time now = 0;
    if (!SDL_GetCurrentTime(&now)) {
        return 0;
    }
    return (int64_t)(now / 1000000);
}

static bool app_prod_is_online(const AppState *state) {
    return state->conn_status == CONN_STATUS_ONLINE;
}

static const ChatMessage *app_prod_row(const AppState *state, uint32_t row) {
    if (row >= state->window.count) {
        return NULL;
    }
    const ChatMessage *msg = &state->window.items[row];
    if (mw_id_is_pending(msg->id) || msg->delivery != MSG_DELIVERY_CONFIRMED) {
        return NULL;  // Only messages the hub has numbered can be pinned or linked.
    }
    return msg;
}

// ===========================================================================
// Read cursors (coalesced; the hub drops floods silently)
// ===========================================================================

static void app_prod_flush_cursor(AppState *state) {
    uint64_t channel_id = state->prod.cursor_pending_channel_id;
    state->prod.cursor_pending_channel_id = 0;
    state->prod.cursor_deadline_ms = 0;
    const DirChannel *channel = dir_find_channel(&state->dir, channel_id);
    if (channel == NULL || !app_prod_is_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_READ_CURSOR;
    cmd.data.read_cursor.channel_id = channel_id;
    cmd.data.read_cursor.last_read_message_id = channel->last_read_id;
    cmd.data.read_cursor.share_receipt = state->prefs.read_receipts;
    app_send_command(state, &cmd);
    state->prod.cursor_last_sent_ms = app_prod_now_ms();
}

void app_prod_queue_cursor(AppState *state, uint64_t channel_id) {
    if (!app_prod_is_online(state) || channel_id == 0) {
        return;  // WELCOME re-sends the active channel's cursor.
    }
    if (state->prod.cursor_pending_channel_id != 0 && state->prod.cursor_pending_channel_id != channel_id) {
        app_prod_flush_cursor(state);  // One pending channel at a time.
    }
    state->prod.cursor_pending_channel_id = channel_id;
    int64_t now = app_prod_now_ms();
    int64_t due = state->prod.cursor_last_sent_ms + APP_CURSOR_SEND_INTERVAL_MS;
    if (state->prod.cursor_last_sent_ms == 0 || now >= due) {
        app_prod_flush_cursor(state);
    } else {
        state->prod.cursor_deadline_ms = due;
    }
}

// Sets our cursor exactly (it may move backward) and recounts the unread
// messages on the store thread (answered through app_prod_on_page).
static void app_prod_set_cursor(AppState *state, DirChannel *channel, uint64_t last_read_id) {
    channel->last_read_id = last_read_id;
    state->prod.cursor_request_id++;
    ErrCode err = store_set_read_cursor(state->store, state->prod.cursor_request_id, channel->id, last_read_id,
                                        state->self_user_id);
    if (err != ERR_OK) {
        LOG_WARN("could not queue a read cursor: %s", err_str(err));
    }
}

// Our cursor, set on another of our devices (or replayed at bootstrap).
static void app_prod_on_own_cursor(AppState *state, const NetEvent *evt) {
    DirChannel *channel = dir_find_channel(&state->dir, evt->data.read_cursor.channel_id);
    uint64_t last_read = evt->data.read_cursor.last_read_message_id;
    if (channel == NULL || last_read == channel->last_read_id) {
        return;
    }
    bool is_backward = last_read < channel->last_read_id;
    // A backward move older than this connection is the hub's stale copy of
    // a cursor we advanced while offline: ours wins (and was just re-sent).
    if (is_backward && evt->data.read_cursor.read_at_ms < state->prod.connected_wall_ms) {
        return;
    }
    if (channel->id == state->active_channel_id && is_backward) {
        state->prod.divider_read_id = last_read;
        state->prod.has_divider = true;
        state->prod.is_holding_unread = true;
    }
    app_prod_set_cursor(state, channel, last_read);
}

// ===========================================================================
// Network events
// ===========================================================================

static void app_prod_request_pins(AppState *state) {
    if (!state->prod.is_pins_open || state->active_channel_id == 0) {
        return;
    }
    state->prod.pins_request_id++;
    ErrCode err = store_request_pins(state->store, state->prod.pins_request_id, state->active_channel_id,
                                     PINS_MAX_PER_CHANNEL);
    state->prod.is_pins_loading = (err == ERR_OK);
    state->prod.needs_pins_refresh = false;
}

static void app_prod_on_pin_update(AppState *state, const NetEvent *evt) {
    PinEntry pin = {
        .channel_id = evt->data.pin_update.channel_id,
        .message_id = evt->data.pin_update.message_id,
        .pinned_by = evt->data.pin_update.pinned_by,
        .pinned_at_ms = evt->data.pin_update.pinned_at_ms,
    };
    if (dir_find_channel(&state->dir, pin.channel_id) == NULL) {
        return;
    }
    bool is_pinned = evt->data.pin_update.is_pinned;
    pins_apply(&state->prod.pins, &pin, is_pinned);
    DbPin row = {pin.channel_id, pin.message_id, pin.pinned_by, pin.pinned_at_ms};
    ErrCode err = store_set_pin(state->store, &row, is_pinned);
    if (err != ERR_OK) {
        LOG_WARN("could not queue a pin: %s", err_str(err));
    }
    if (state->prod.is_pins_open && pin.channel_id == state->active_channel_id) {
        // The store answers in queue order, so the panel sees this write.
        if (state->prod.is_pins_loading) {
            state->prod.needs_pins_refresh = true;
        } else {
            app_prod_request_pins(state);
        }
    }
}

static void app_prod_on_receipt(AppState *state, const NetEvent *evt) {
    ReceiptEntry entry = {
        .channel_id = evt->data.read_cursor.channel_id,
        .user_id = evt->data.read_cursor.user_id,
        .last_read_id = evt->data.read_cursor.last_read_message_id,
        .read_at_ms = evt->data.read_cursor.read_at_ms,
    };
    if (dir_is_member(&state->dir, entry.channel_id, entry.user_id)) {
        receipts_apply(&state->prod.receipts, &entry);
    }
}

void app_prod_on_net_event(AppState *state, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_PIN_UPDATE:
        app_prod_on_pin_update(state, evt);
        break;
    case NET_EVT_TYPING:
        if (evt->data.typing.user_id != state->self_user_id &&
            dir_is_member(&state->dir, evt->data.typing.channel_id, evt->data.typing.user_id)) {
            typing_on_peer(&state->prod.typing, evt->data.typing.channel_id, evt->data.typing.user_id,
                           app_prod_now_ms());
        }
        break;
    case NET_EVT_READ_CURSOR:
        if (evt->data.read_cursor.user_id == state->self_user_id) {
            app_prod_on_own_cursor(state, evt);
        } else {
            app_prod_on_receipt(state, evt);
        }
        break;
    case NET_EVT_SCHEDULED_ITEM:
    case NET_EVT_SCHEDULED_LIST_DONE:
    case NET_EVT_BOOKMARK_SYNC:
        app_prod_b_on_net_event(state, evt);
        break;
    default:
        break;
    }
    state->needs_redraw = true;
}

void app_prod_on_welcome(AppState *state) {
    // The bootstrap re-sends every pin and cursor: start from the hub's view.
    pins_clear(&state->prod.pins);
    receipts_clear(&state->prod.receipts);
    typing_clear(&state->prod.typing);
    ErrCode err = store_clear_pins(state->store);
    if (err != ERR_OK) {
        LOG_WARN("could not queue clearing pins: %s", err_str(err));
    }
    state->prod.connected_wall_ms = app_prod_wall_ms();
    state->prod.cursor_last_sent_ms = 0;
    if (state->active_channel_id != 0) {
        app_prod_queue_cursor(state, state->active_channel_id);
    }
    app_prod_b_on_welcome(state);
}

void app_prod_on_disconnected(AppState *state) {
    typing_clear(&state->prod.typing);
    state->prod.cursor_pending_channel_id = 0;
    state->prod.cursor_deadline_ms = 0;
    app_prod_b_on_disconnected(state);
}

void app_prod_on_message(AppState *state, uint64_t channel_id, uint64_t author_id) {
    if (typing_on_message(&state->prod.typing, channel_id, author_id)) {
        state->needs_redraw = true;
    }
}

// ===========================================================================
// Typing (ours)
// ===========================================================================

void app_prod_on_composer_edit(AppState *state) {
    bool is_composer = state->modal == MODAL_NONE && !(state->thread.is_open && state->thread.has_focus);
    if (!is_composer || state->input.len == 0 || state->active_channel_id == 0 || !app_prod_is_online(state)) {
        return;
    }
    if (typing_should_send(&state->prod.typing, state->active_channel_id, app_prod_now_ms())) {
        NetCommand cmd = {0};
        cmd.type = NET_CMD_TYPING;
        cmd.data.typing.channel_id = state->active_channel_id;
        app_send_command(state, &cmd);
    }
}

void app_prod_on_own_send(AppState *state) {
    typing_on_own_send(&state->prod.typing);
}

// ===========================================================================
// Deadlines (event-driven: -1 when idle)
// ===========================================================================

int64_t app_prod_next_deadline_ms(const AppState *state) {
    int64_t due = typing_next_deadline(&state->prod.typing);
    int64_t cursor_due = state->prod.cursor_deadline_ms;
    if (cursor_due != 0 && (due < 0 || cursor_due < due)) {
        due = cursor_due;
    }
    int64_t rem_due = app_prod_b_next_reminder_deadline_ms(state, app_prod_now_ms());
    if (rem_due >= 0 && (due < 0 || rem_due < due)) {
        due = rem_due;
    }
    return due;
}

void app_prod_tick(AppState *state, int64_t now_ms) {
    if (typing_expire(&state->prod.typing, now_ms)) {
        state->needs_redraw = true;
    }
    if (state->prod.cursor_deadline_ms != 0 && now_ms >= state->prod.cursor_deadline_ms) {
        app_prod_flush_cursor(state);
    }
    app_prod_b_check_reminders(state);
}

// ===========================================================================
// Channel switches and unreads
// ===========================================================================

void app_prod_on_channel_switch(AppState *state, const DirChannel *channel) {
    state->prod.divider_read_id = channel->last_read_id;
    state->prod.has_divider = channel->unread_count > 0;
    state->prod.is_holding_unread = false;
    state->prod.pin_row_count = 0;
    app_prod_request_pins(state);
}

void app_prod_mark_unread(AppState *state, uint32_t row) {
    const ChatMessage *msg = app_prod_row(state, row);
    DirChannel *channel = dir_find_channel(&state->dir, state->active_channel_id);
    if (msg == NULL || channel == NULL) {
        return;
    }
    uint64_t cursor = unread_cursor_for_mark_unread(msg->id);
    state->prod.divider_read_id = cursor;
    state->prod.has_divider = true;
    state->prod.is_holding_unread = true;  // Until the channel is left.
    app_prod_set_cursor(state, channel, cursor);
    app_prod_queue_cursor(state, channel->id);
    app_notice(state, "Marked unread from here.");
}

void app_prod_jump_to_unread(AppState *state) {
    if (!state->prod.has_divider || state->active_channel_id == 0) {
        return;
    }
    size_t index = unread_divider_index(&state->window, state->prod.divider_read_id, state->self_user_id);
    if (index != UNREAD_NO_DIVIDER) {
        state->feed_anchor.is_set = true;
        state->feed_anchor.message_id = state->window.items[index].id;
        state->feed_anchor.offset = 48.0f;  // Leave the divider itself in view.
        state->should_scroll_to_bottom = false;
    } else if (state->prod.divider_read_id != 0) {
        // Not loaded: open the page that ends with the last read message.
        app_jump_to_message(state, state->active_channel_id, state->prod.divider_read_id);
    }
    state->needs_redraw = true;
}

void app_prod_toggle_unreads_filter(AppState *state) {
    state->prod.is_unreads_filter = !state->prod.is_unreads_filter;
    state->needs_redraw = true;
}

void app_prod_cycle_unread(AppState *state, bool is_forward) {
    static uint32_t counts[DIR_MAX_CHANNELS];  // UI thread only.
    size_t count = state->dir.channel_count;
    if (count > DIR_MAX_CHANNELS) {
        count = DIR_MAX_CHANNELS;
    }
    for (size_t i = 0; i < count; i++) {
        counts[i] = state->dir.channels[i].unread_count;
    }
    int32_t current = dir_channel_index(&state->dir, state->active_channel_id);
    size_t from = (current < 0) ? SIZE_MAX : (size_t)current;
    size_t next = unread_next_channel(counts, count, from, is_forward);
    if (next == SIZE_MAX) {
        app_notice(state, "No other channel has unread messages.");
        return;
    }
    app_switch_channel(state, state->dir.channels[next].id);
}

// ===========================================================================
// Pins
// ===========================================================================

static void app_prod_send_pin(AppState *state, uint64_t message_id, bool is_pinned) {
    if (!app_prod_is_online(state)) {
        app_notice(state, "Not connected: pins change once you are back online.");
        return;
    }
    if (is_pinned && pins_count_in(&state->prod.pins, state->active_channel_id) >= PINS_MAX_PER_CHANNEL) {
        app_notice(state, "This channel already has %u pinned messages.", (unsigned)PINS_MAX_PER_CHANNEL);
        return;
    }
    NetCommand cmd = {0};
    cmd.type = NET_CMD_PIN_SET;
    cmd.data.pin_set.channel_id = state->active_channel_id;
    cmd.data.pin_set.message_id = message_id;
    cmd.data.pin_set.is_pinned = is_pinned;
    app_send_command(state, &cmd);
}

void app_prod_toggle_pin(AppState *state, uint32_t row) {
    const ChatMessage *msg = app_prod_row(state, row);
    if (msg == NULL || msg->is_deleted) {
        return;
    }
    bool is_pinned = pins_contains(&state->prod.pins, state->active_channel_id, msg->id);
    app_prod_send_pin(state, msg->id, !is_pinned);
}

void app_prod_toggle_pins_panel(AppState *state) {
    state->prod.is_pins_open = !state->prod.is_pins_open;
    state->prod.pin_row_count = 0;
    if (state->prod.is_pins_open && state->thread.is_open) {
        app_thread_close(state);  // One side panel at a time.
    }
    app_prod_request_pins(state);
    state->needs_redraw = true;
}

void app_prod_pin_jump(AppState *state, uint32_t pin_row) {
    if (pin_row < state->prod.pin_row_count) {
        app_jump_to_message(state, state->active_channel_id, state->prod.pin_rows[pin_row].message_id);
    }
}

void app_prod_pin_unpin(AppState *state, uint32_t pin_row) {
    if (pin_row < state->prod.pin_row_count) {
        app_prod_send_pin(state, state->prod.pin_rows[pin_row].message_id, false);
    }
}

// One line of the body: control characters and newlines become spaces,
// cut on a UTF-8 boundary.
static void app_prod_preview(StrSlice body, char *out, size_t cap) {
    size_t n = (body.len < cap - 1u) ? body.len : cap - 1u;
    while (n > 0 && n < body.len && ((unsigned char)body.ptr[n] & 0xC0u) == 0x80u) {
        n--;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)body.ptr[i];
        out[i] = (c < 0x20u || c == 0x7Fu) ? ' ' : (char)c;
    }
    out[n] = '\0';
}

static void app_prod_fill_pin_rows(AppState *state, const StorePage *page) {
    static char display[PROTO_MAX_TEXT_BYTES];  // UI thread only.
    uint32_t n = 0;
    for (uint32_t i = 0; i < page->count && n < PINS_MAX_PER_CHANNEL; i++) {
        AppPinRow *row = &state->prod.pin_rows[n];
        memset(row, 0, sizeof(*row));
        row->message_id = page->rows[i].id;
        row->author_id = page->rows[i].author_id;
        row->sent_at_ms = page->rows[i].sent_at_ms;
        StrSlice author = store_page_author(page, i);
        snprintf(row->author, sizeof(row->author), "%.*s", (int)author.len, author.ptr);
        StrSlice body = page->rows[i].is_deleted ? str_from_cstr("This message was deleted.")
                                                 : app_display_text(store_page_body(page, i), display,
                                                                    sizeof(display));
        if (body.len == 0 && page->rows[i].has_attachment) {
            body = str_from_cstr("[attachment]");
        }
        app_prod_preview(body, row->preview, sizeof(row->preview));
        n++;
    }
    state->prod.pin_row_count = n;
}

static void app_prod_on_cursor_page(AppState *state, const StorePage *page) {
    DirChannel *channel = dir_find_channel(&state->dir, page->channel_id);
    // A later local mark-read moved the cursor again: this count is stale.
    if (channel == NULL || page->has_failed || channel->last_read_id != page->last_read_id) {
        return;
    }
    bool is_reading = channel->id == state->active_channel_id && !state->prod.is_holding_unread;
    channel->unread_count = is_reading ? 0u : page->unread_count;
}

bool app_prod_on_page(AppState *state, const StorePage *page) {
    if (page->is_read_cursor) {
        app_prod_on_cursor_page(state, page);
        state->needs_redraw = true;
        return true;
    }
    if (!page->is_pins) {
        return false;
    }
    bool is_current = page->request_id == state->prod.pins_request_id &&
                      page->channel_id == state->active_channel_id;
    if (is_current) {
        state->prod.is_pins_loading = false;
        if (!page->has_failed) {
            app_prod_fill_pin_rows(state, page);
        }
        if (state->prod.needs_pins_refresh) {
            app_prod_request_pins(state);
        }
        state->needs_redraw = true;
    }
    return true;
}

void app_prod_on_stored_pin(const DbPin *pin, void *userdata) {
    AppState *state = userdata;
    PinEntry entry = {pin->channel_id, pin->message_id, pin->pinned_by, pin->pinned_at_ms};
    pins_apply(&state->prod.pins, &entry, true);
}

// ===========================================================================
// Permalinks
// ===========================================================================

void app_prod_copy_link(AppState *state, uint32_t row) {
    const ChatMessage *msg = app_prod_row(state, row);
    if (msg == NULL) {
        return;
    }
    char uri[PERMALINK_MAX_URI_BYTES + 1];
    size_t len = 0;
    ErrCode err = ERR_INVALID_ARG;
    if (state->account.has_hub_identity) {
        err = permalink_format(str_from_cstr(state->account.hub_fingerprint), state->active_channel_id, msg->id,
                               uri, sizeof(uri), &len);
    }
    if (err != ERR_OK) {
        app_notice(state, "No link yet: this workspace's hub identity is not known.");
        return;
    }
    if (!SDL_SetClipboardText(uri)) {
        app_notice(state, "Could not copy the link.");
        return;
    }
    app_notice(state, "Link copied: %s", uri);
}

bool app_permalink_is_ours(const AppState *state, const Permalink *link) {
    return state->has_account && state->account.has_hub_identity &&
           permalink_matches_hub(link, str_from_cstr(state->account.hub_fingerprint));
}

bool app_open_permalink(AppState *state, const Permalink *link) {
    if (link == NULL || !app_permalink_is_ours(state, link)) {
        return false;
    }
    // Local only: the link selects a channel we already belong to. It never
    // joins, connects or sends a message.
    if (dir_find_channel(&state->dir, link->channel_id) == NULL) {
        app_notice(state, "That link points to a channel you are not a member of.");
        return true;
    }
    app_jump_to_message(state, link->channel_id, link->message_id);
    return true;
}
