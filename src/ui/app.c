#include "ui/app.h"

#include <stdalign.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "core/log.h"
#include "db/db.h"
#include "db/store.h"
#include "ui/view.h"

// Wall-clock time for message timestamps (not monotonic: shown to users).
static int64_t app_now_ms(void) {
    SDL_Time now_ns = 0;
    if (!SDL_GetCurrentTime(&now_ns)) {
        return 0;
    }
    return (int64_t)(now_ns / 1000000);
}

StrSlice app_peer_label(const AppState *state) {
    if (state->has_peer_name) {
        return str_from_cstr(state->peer_name);
    }
    return str_from_cstr("peer");
}

// ===========================================================================
// View message list (view arena)
// ===========================================================================

// Keeps the newest half of the messages in a fresh arena. This is the
// "view arena reset" from the memory model: one bulk free instead of
// per-message bookkeeping.
static ErrCode app_compact_view(AppState *state) {
    Arena fresh = {0};
    ErrCode err = arena_init(&fresh, APP_VIEW_ARENA_BYTES);
    if (err != ERR_OK) {
        return err;
    }
    ChatMessage *messages = arena_alloc_array(&fresh, APP_MAX_VIEW_MESSAGES, sizeof(ChatMessage),
                                              alignof(ChatMessage));
    size_t keep = state->message_count / 2;
    size_t first = state->message_count - keep;
    for (size_t i = 0; i < keep && messages != NULL; i++) {
        ChatMessage msg = state->messages[first + i];
        msg.author = arena_copy_str(&fresh, msg.author);
        msg.body = arena_copy_str(&fresh, msg.body);
        messages[i] = msg;
    }
    if (messages == NULL) {
        arena_destroy(&fresh);
        return ERR_OUT_OF_MEMORY;
    }
    arena_destroy(&state->view_arena);
    state->view_arena = fresh;
    state->messages = messages;
    state->message_count = keep;
    return ERR_OK;
}

static bool app_try_append(AppState *state, ChatMessageKind kind, StrSlice author, StrSlice body,
                           int64_t sent_at_ms) {
    if (state->message_count >= APP_MAX_VIEW_MESSAGES) {
        return false;
    }
    StrSlice author_copy = arena_copy_str(&state->view_arena, author);
    StrSlice body_copy = arena_copy_str(&state->view_arena, body);
    if (author_copy.ptr == NULL || body_copy.ptr == NULL) {
        return false;
    }
    ChatMessage *msg = &state->messages[state->message_count++];
    msg->kind = kind;
    msg->author = author_copy;
    msg->body = body_copy;
    msg->sent_at_ms = sent_at_ms;
    return true;
}

static void app_append_message(AppState *state, ChatMessageKind kind, StrSlice author,
                               StrSlice body, int64_t sent_at_ms) {
    if (!app_try_append(state, kind, author, body, sent_at_ms)) {
        if (app_compact_view(state) != ERR_OK ||
            !app_try_append(state, kind, author, body, sent_at_ms)) {
            LOG_ERROR("could not add message to the view");
            return;
        }
    }
    state->needs_redraw = true;
}

__attribute__((format(printf, 2, 3)))
static void app_notice(AppState *state, const char *fmt, ...) {
    char text[APP_MAX_NOTICE_BYTES];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    if (n < 0) {
        return;
    }
    size_t len = SDL_min((size_t)n, sizeof(text) - 1);
    bool was_at_bottom = ui_feed_is_at_bottom();
    app_append_message(state, MSG_KIND_SYSTEM, str_make("", 0), str_make(text, len), app_now_ms());
    state->should_scroll_to_bottom |= was_at_bottom;
}

static void app_persist(AppState *state, bool is_outgoing, StrSlice author, StrSlice body,
                        int64_t sent_at_ms) {
    DbMessage row = {0};
    row.is_outgoing = is_outgoing;
    row.author = author;
    row.body = body;
    row.sent_at_ms = sent_at_ms;
    row.received_at_ms = app_now_ms();
    ErrCode err = store_insert_message(state->store, &row);
    if (err != ERR_OK) {
        LOG_ERROR("message not saved to history: %s", err_str(err));
    }
}

// ===========================================================================
// Network events -> state (the reducer)
// ===========================================================================

static ConnStatus app_idle_status(const AppState *state) {
    return state->config.is_listener ? CONN_STATUS_LISTENING : CONN_STATUS_CONNECTING;
}

static void app_on_text_received(AppState *state, const NetEvent *evt) {
    StrSlice body = str_make(evt->data.text_received.text, evt->data.text_received.text_len);
    StrSlice author = app_peer_label(state);
    int64_t sent_at = evt->data.text_received.sent_at_ms;
    bool was_at_bottom = ui_feed_is_at_bottom();
    app_append_message(state, MSG_KIND_INCOMING, author, body, sent_at);
    app_persist(state, false, author, body, sent_at);
    state->should_scroll_to_bottom |= was_at_bottom;
}

static void app_apply_net_event(AppState *state, const NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_LISTENING:
        state->conn_status = CONN_STATUS_LISTENING;
        state->listening_port = evt->data.listening.port;
        app_notice(state, "Listening on port %u. Waiting for a peer to connect.",
                   (unsigned)state->listening_port);
        break;
    case NET_EVT_SECURED:
        state->conn_status = CONN_STATUS_SECURE;
        memcpy(state->safety_code, evt->data.secured.safety_code, sizeof(state->safety_code));
        app_notice(state, "Encrypted connection established. Safety code: %s (compare it with "
                          "your peer to rule out interception).", state->safety_code);
        break;
    case NET_EVT_PEER_NAME:
        state->has_peer_name = true;
        memcpy(state->peer_name, evt->data.peer_name.name, sizeof(state->peer_name));
        app_notice(state, "You are chatting with %s.", state->peer_name);
        break;
    case NET_EVT_TEXT_RECEIVED:
        app_on_text_received(state, evt);
        break;
    case NET_EVT_SEND_FAILED:
        app_notice(state, "A message was not delivered (%s).", err_str(evt->data.send_failed.reason));
        break;
    case NET_EVT_DISCONNECTED:
        state->conn_status = app_idle_status(state);
        state->has_peer_name = false;
        state->safety_code[0] = '\0';
        if (evt->data.disconnected.reason == ERR_TIMEOUT) {
            // Usually means the port belongs to some other service.
            app_notice(state, "Handshake timed out: the program on that port did not answer "
                              "like a Clack peer. Check the port number.");
        } else {
            app_notice(state, "Peer disconnected (%s).", err_str(evt->data.disconnected.reason));
        }
        break;
    case NET_EVT_ERROR:
        if (state->config.is_listener) {
            state->conn_status = CONN_STATUS_IDLE;
            app_notice(state, "Could not listen on port %u: %s. Restart with another --listen port.",
                       (unsigned)state->config.port, err_str(evt->data.error.code));
        } else {
            app_notice(state, "Network error: %s.", err_str(evt->data.error.code));
        }
        break;
    }
    state->needs_redraw = true;
}

void app_drain_net_events(AppState *state) {
    NetEvent evt = {0};
    while (transport_poll_event(state->transport, &evt)) {
        app_apply_net_event(state, &evt);
        net_event_release(&evt);
    }
}

// ===========================================================================
// User input
// ===========================================================================

static void app_send_input(AppState *state) {
    StrSlice text = input_edit_trimmed(&state->input);
    if (text.len == 0) {
        return;
    }
    if (state->conn_status != CONN_STATUS_SECURE) {
        // Keep the draft so the user can send it once a peer connects.
        app_notice(state, "Not connected yet: your message was kept in the input box.");
        return;
    }
    int64_t now = app_now_ms();
    NetCommand cmd = {0};
    ErrCode err = net_command_make_send_text(state->next_msg_id, now, text, &cmd);
    if (err == ERR_OK) {
        err = transport_send(state->transport, &cmd);
    }
    if (err != ERR_OK) {
        net_command_release(&cmd);
        app_notice(state, "Could not send message (%s).", err_str(err));
        return;
    }
    state->next_msg_id++;
    StrSlice author = str_from_cstr(state->config.local_name);
    app_append_message(state, MSG_KIND_OUTGOING, author, text, now);
    app_persist(state, true, author, text, now);
    input_edit_clear(&state->input);
    state->should_scroll_to_bottom = true;
}

static void app_paste(AppState *state) {
    char *clip = SDL_GetClipboardText();
    if (clip != NULL) {
        // input_edit_insert validates UTF-8 and strips control characters.
        state->needs_redraw |= input_edit_insert(&state->input, str_from_cstr(clip));
        SDL_free(clip);
    }
}

// Part 1 has no selection: copy/cut act on the whole input line.
static void app_copy(AppState *state, bool should_cut) {
    if (state->input.len == 0) {
        return;
    }
    SDL_SetClipboardText(state->input.text);  // Always NUL-terminated.
    if (should_cut) {
        input_edit_clear(&state->input);
        state->needs_redraw = true;
    }
}

static bool app_handle_shortcut(AppState *state, SDL_Keycode key) {
    switch (key) {
    case SDLK_V: app_paste(state); return true;
    case SDLK_C: app_copy(state, false); return true;
    case SDLK_X: app_copy(state, true); return true;
    default:     return false;
    }
}

static void app_handle_key(AppState *state, const SDL_KeyboardEvent *key) {
    // Cmd on macOS, Ctrl elsewhere.
    bool is_primary_mod = (key->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    if (is_primary_mod && app_handle_shortcut(state, key->key)) {
        return;
    }
    InputEdit *input = &state->input;
    bool changed = false;
    switch (key->key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:  app_send_input(state); changed = true; break;
    case SDLK_BACKSPACE: changed = input_edit_backspace(input); break;
    case SDLK_DELETE:    changed = input_edit_delete(input); break;
    case SDLK_LEFT:      changed = input_edit_move_left(input); break;
    case SDLK_RIGHT:     changed = input_edit_move_right(input); break;
    case SDLK_HOME:      changed = input_edit_move_home(input); break;
    case SDLK_END:       changed = input_edit_move_end(input); break;
    default:             break;
    }
    state->needs_redraw |= changed;
}

void app_handle_sdl_event(AppState *state, const SDL_Event *event) {
    switch (event->type) {
    case SDL_EVENT_QUIT:
        state->should_quit = true;
        break;
    case SDL_EVENT_TEXT_INPUT:
        state->needs_redraw |= input_edit_insert(&state->input, str_from_cstr(event->text.text));
        break;
    case SDL_EVENT_KEY_DOWN:
        app_handle_key(state, &event->key);
        break;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_EXPOSED:
        state->needs_redraw = true;
        break;
    default:
        break;
    }
}

// ===========================================================================
// Lifecycle
// ===========================================================================

_Static_assert(APP_MAX_NOTICE_BYTES <= APP_MAX_MESSAGE_BYTES, "notices must fit the per-message bound");

static void app_on_history_row(const DbMessage *row, void *userdata) {
    AppState *state = userdata;
    // The database file is outside our control. Rows beyond the protocol
    // limits are skipped, which keeps APP_VIEW_ARENA_BYTES a true upper bound.
    if (row->body.len > PROTO_MAX_TEXT_BYTES || row->author.len > PROTO_MAX_NAME_BYTES) {
        LOG_WARN("skipping oversized stored message");
        return;
    }
    ChatMessageKind kind = row->is_outgoing ? MSG_KIND_OUTGOING : MSG_KIND_INCOMING;
    app_append_message(state, kind, row->author, row->body, row->sent_at_ms);
}

// Synchronous history load: runs once at startup, before the window loop.
static ErrCode app_open_storage(AppState *state) {
    DbContext *db = NULL;
    ErrCode err = db_open(state->config.db_path, &db);
    if (err != ERR_OK) {
        return err;
    }
    err = db_load_recent_messages(db, APP_HISTORY_LOAD, app_on_history_row, state);
    if (err == ERR_OK) {
        LOG_INFO("loaded %zu messages from history", state->message_count);
        err = store_start(&db, &state->store);  // Ownership of db moves on success.
    }
    db_close(&db);
    return err;
}

static ErrCode app_start_network(AppState *state, NetWakeFn wake_fn, void *wake_userdata) {
    ErrCode err = transport_start(str_from_cstr(state->config.local_name), wake_fn, wake_userdata,
                                  &state->transport);
    if (err != ERR_OK) {
        return err;
    }
    NetCommand cmd = {0};
    if (state->config.is_listener) {
        cmd.type = NET_CMD_LISTEN;
        cmd.data.listen.port = state->config.port;
    } else {
        cmd.type = NET_CMD_CONNECT;
        memcpy(cmd.data.connect.host, state->config.remote_host, sizeof(cmd.data.connect.host));
        cmd.data.connect.port = state->config.port;
        state->conn_status = CONN_STATUS_CONNECTING;
    }
    return transport_send(state->transport, &cmd);
}

ErrCode app_init(AppState *state, const AppConfig *config, NetWakeFn wake_fn, void *wake_userdata) {
    if (state == NULL || config == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(state, 0, sizeof(*state));
    state->config = *config;
    state->next_msg_id = 1;
    input_edit_clear(&state->input);

    ErrCode err = arena_init(&state->view_arena, APP_VIEW_ARENA_BYTES);
    if (err != ERR_OK) {
        return err;
    }
    state->messages = arena_alloc_array(&state->view_arena, APP_MAX_VIEW_MESSAGES,
                                        sizeof(ChatMessage), alignof(ChatMessage));
    if (state->messages == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    err = app_open_storage(state);
    if (err == ERR_OK) {
        err = app_start_network(state, wake_fn, wake_userdata);
    }
    state->needs_redraw = true;
    state->should_scroll_to_bottom = true;
    return err;
}

void app_shutdown(AppState *state) {
    if (state == NULL) {
        return;
    }
    // Network first so no new messages arrive, then flush pending writes.
    transport_stop(&state->transport);
    store_stop(&state->store);
    arena_destroy(&state->view_arena);
    state->messages = NULL;
    state->message_count = 0;
}
