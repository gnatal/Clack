// The workspaces of one window (Part 13). See workspaces.h.
//
// Isolation: every workspace is its own AppState, opened from its own
// AppConfig, so its database ("clack-<user>@<host>-<port>.db"), media cache
// ("<db>-media"), search index (inside that database) and keychain items
// ("<user>@<host:port>") never overlap with another's. Two workspaces may
// not be the same account: is_account_open_elsewhere() refuses a second
// session on the same files, and ws_record() refuses a second entry with
// the same (hub identity, user id) reached through another address.

#include "workspaces.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "ui/components/chat_feed.h"
#include "ui/os_notify.h"
#include "ui/view.h"

// ===========================================================================
// Sessions
// ===========================================================================

static bool ws_same_account(const AppConfig *a, const AppConfig *b) {
    return a->server_port == b->server_port && strcmp(a->user_name, b->user_name) == 0 &&
           strcmp(a->server_host, b->server_host) == 0;
}

static bool ws_is_account_open_elsewhere(const struct AppState *self, const AppConfig *next, void *ctx) {
    const Workspaces *ws = ctx;
    for (uint32_t i = 0; i < ws->count; i++) {
        const AppState *other = ws->apps[i];
        if (other != self && other->has_account && ws_same_account(&other->config, next)) {
            return true;
        }
    }
    return false;
}

static void ws_update_title(Workspaces *ws) {
    const AppState *app = ws->apps[ws->active];
    char server[ACCOUNT_ENDPOINT_MAX_BYTES];
    app_server_label(&app->config, server, sizeof(server));
    const char *place = (app->workspace.name[0] != '\0') ? app->workspace.name : server;
    char title[160];
    if (app->config.user_name[0] != '\0') {
        int written = snprintf(title, sizeof(title), "Clack - %s - %s", place, app->config.user_name);
        if (written < 0) {
            title[0] = '\0';  // A long title is just cut short; that is fine.
        }
    } else {
        snprintf(title, sizeof(title), "Clack - add a workspace");
    }
    SDL_SetWindowTitle(ws->window, title);
}

static ErrCode ws_open_session(Workspaces *ws, const AppConfig *config, bool is_added) {
    if (ws->count >= APP_MAX_WORKSPACES) {
        return ERR_LIMIT_REACHED;
    }
    AppState *app = calloc(1, sizeof(*app));
    if (app == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ErrCode err = app_init(app, config, ws->renderer, ws->wake_fn, ws->wake_userdata);
    if (err != ERR_OK) {
        app_shutdown(app);
        free(app);
        app = NULL;
        return err;
    }
    app->is_added_workspace = is_added;
    app->notify.os = ws->os;  // Borrowed: workspaces_close() destroys it.
    app->is_account_open_elsewhere = ws_is_account_open_elsewhere;
    app->workspace_ctx = ws;
    ws->apps[ws->count] = app;
    ws->is_listed[ws->count] = false;
    ws->count++;
    return ERR_OK;
}

static void ws_close_session(Workspaces *ws, uint32_t index) {
    if (index >= ws->count || ws->count <= 1) {
        return;  // The window always keeps one workspace.
    }
    app_shutdown(ws->apps[index]);
    free(ws->apps[index]);
    ws->apps[index] = NULL;
    for (uint32_t i = index; i + 1 < ws->count; i++) {
        ws->apps[i] = ws->apps[i + 1];
        ws->is_listed[i] = ws->is_listed[i + 1];
    }
    ws->count--;
    ws->apps[ws->count] = NULL;
    if (ws->active >= index && ws->active > 0) {
        ws->active--;
    }
}

static ErrCode ws_config_for_entry(const Workspaces *ws, const WorkspaceEntry *entry, AppConfig *out) {
    AppConfig c = ws->base;
    memcpy(c.user_name, entry->user_name, sizeof(c.user_name));
    memcpy(c.server_host, entry->host, sizeof(c.server_host));
    c.server_port = entry->port;
    c.use_tls = entry->use_tls;
    AccountRef ref = {0};
    memcpy(ref.user_name, entry->user_name, sizeof(ref.user_name));
    memcpy(ref.host, entry->host, sizeof(ref.host));
    ref.port = entry->port;
    ErrCode err = account_db_path(c.data_dir, &ref, c.db_path, sizeof(c.db_path));
    if (err == ERR_OK) {
        *out = c;
    }
    return err;
}

// ===========================================================================
// Open / close
// ===========================================================================

static void ws_load_list(Workspaces *ws) {
    int n = snprintf(ws->list_path, sizeof(ws->list_path), "%s%s", ws->base.data_dir, WORKSPACE_FILE_NAME);
    if (n <= 0 || (size_t)n >= sizeof(ws->list_path)) {
        ws->list_path[0] = '\0';
        return;
    }
    ErrCode err = workspace_list_load(ws->list_path, &ws->list);
    if (err != ERR_OK && err != ERR_NOT_FOUND) {
        LOG_WARN("ignoring the saved workspace list: %s", err_str(err));
        memset(&ws->list, 0, sizeof(ws->list));
    }
}

static void ws_open_saved(Workspaces *ws) {
    for (uint32_t i = 0; i < ws->list.count; i++) {
        AppConfig config = {0};
        ErrCode err = ws_config_for_entry(ws, &ws->list.entries[i], &config);
        if (err == ERR_OK) {
            config.initial_channel[0] = '\0';
            err = ws_open_session(ws, &config, false);
        }
        if (err != ERR_OK) {
            LOG_WARN("could not open saved workspace %u: %s", i + 1u, err_str(err));
        }
    }
}

ErrCode workspaces_open(Workspaces *ws, const AppConfig *config, bool is_explicit_account, SDL_Window *window,
                        SDL_Renderer *renderer, AppWakeFn wake_fn, void *wake_userdata) {
    memset(ws, 0, sizeof(*ws));
    ws->window = window;
    ws->renderer = renderer;
    ws->wake_fn = wake_fn;
    ws->wake_userdata = wake_userdata;
    ws->base = *config;
    ws->base.user_name[0] = '\0';
    ws->base.db_path[0] = '\0';
    ws->base.has_explicit_db = false;
    ws->base.initial_channel[0] = '\0';
    // Part 22: a --password-stdin password belongs to the --name account
    // only; workspaces opened later from `base` never see it.
    crypto_wipe(ws->base.stdin_password, sizeof(ws->base.stdin_password));
    ws->base.stdin_password_len = 0;
    ws->base.has_password_stdin_flag = false;
    ws_load_list(ws);
    // Benchmarks and screenshots measure one workspace, as before Part 13.
    bool is_headless_run = config->bench_frames > 0 || config->bench_startup || config->bench_memory_s > 0 ||
                           config->screenshot_path != NULL;
    bool is_single = is_explicit_account || is_headless_run;
    if (!is_headless_run && os_notify_create(window, wake_fn, wake_userdata, &ws->os) != ERR_OK) {
        ws->os = NULL;  // Best effort: the app works without banners or a tray.
    }
    if (!is_single) {
        ws_open_saved(ws);
    }
    ErrCode err = ERR_OK;
    if (ws->count == 0) {
        err = ws_open_session(ws, config, false);
    }
    if (ws->count > 0) {
        ws_update_title(ws);
    }
    return err;
}

void workspaces_close(Workspaces *ws) {
    for (uint32_t i = 0; i < ws->count; i++) {
        app_shutdown(ws->apps[i]);
        free(ws->apps[i]);
        ws->apps[i] = NULL;
    }
    ws->count = 0;
    os_notify_destroy(&ws->os);
}

AppState *workspaces_active(Workspaces *ws) {
    return (ws->count > 0) ? ws->apps[ws->active] : NULL;
}

// ===========================================================================
// Events
// ===========================================================================

void workspaces_drain(Workspaces *ws) {
    bool has_background_change = false;
    for (uint32_t i = 0; i < ws->count; i++) {
        app_drain_events(ws->apps[i]);
        if (i != ws->active && ws->apps[i]->needs_redraw) {
            ws->apps[i]->needs_redraw = false;  // Not drawn; its tile may change.
            has_background_change = true;
        }
    }
    if (has_background_change && ws->count > 0) {
        ws->apps[ws->active]->needs_redraw = true;
    }
}

bool workspaces_has_backlog(const Workspaces *ws) {
    for (uint32_t i = 0; i < ws->count; i++) {
        if (ws->apps[i]->has_backlog) {
            return true;
        }
    }
    return false;
}

bool workspaces_should_quit(const Workspaces *ws) {
    for (uint32_t i = 0; i < ws->count; i++) {
        if (ws->apps[i]->should_quit) {
            return true;
        }
    }
    return ws->count == 0;
}

// Leaves the feed where it was (Clay's scroll state is per element id, so it
// is shared by all workspaces): the outgoing feed's anchor is saved, the
// incoming one restored on the next frame.
static void ws_switch(Workspaces *ws, uint32_t index, Arena *frame) {
    if (index >= ws->count || index == ws->active) {
        return;
    }
    AppState *old = ws->apps[ws->active];
    old->saved_feed_anchor = ui_feed_capture_anchor(old, frame);
    old->selection.is_dragging = false;
    old->is_input_dragging = false;
    ws->active = index;
    AppState *app = ws->apps[index];
    chat_feed_forget_layout();
    app_prefs_init(app);  // Picks up a theme or zoom changed in another workspace.
    app->feed_anchor = app->saved_feed_anchor;
    app->should_scroll_to_bottom = !app->saved_feed_anchor.is_set;
    app->needs_redraw = true;
    ws_update_title(ws);
}

static bool ws_handle_switch_key(Workspaces *ws, const SDL_Event *event, Arena *frame) {
    if (event->type != SDL_EVENT_KEY_DOWN || event->key.repeat) {
        return false;
    }
    SDL_Keymod mod = event->key.mod;
    bool is_primary = (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    bool is_plain = (mod & (SDL_KMOD_ALT | SDL_KMOD_SHIFT)) == 0;
    SDL_Keycode key = event->key.key;
    if (!is_primary || !is_plain || key < SDLK_1 || key > SDLK_9) {
        return false;
    }
    ws_switch(ws, (uint32_t)(key - SDLK_1), frame);
    return true;
}

int64_t workspaces_next_deadline_ms(const Workspaces *ws) {
    int64_t due = -1;
    for (uint32_t i = 0; i < ws->count; i++) {
        int64_t deadlines[3] = {app_prod_next_deadline_ms(ws->apps[i]),
                                app_account_next_deadline_ms(ws->apps[i]),
                                app_channels_next_deadline_ms(ws->apps[i])};
        for (size_t k = 0; k < 3u; k++) {
            if (deadlines[k] >= 0 && (due < 0 || deadlines[k] < due)) {
                due = deadlines[k];
            }
        }
    }
    return due;
}

// Tray menu actions apply to the whole window (every workspace).
static void ws_apply_tray(Workspaces *ws, OsNotifyAction action) {
    switch (action) {
    case OS_NOTIFY_ACTION_SHOW:
        SDL_ShowWindow(ws->window);
        SDL_RaiseWindow(ws->window);
        break;
    case OS_NOTIFY_ACTION_TOGGLE_DND: {
        bool is_dnd = app_notify_is_dnd(ws->apps[ws->active]);
        for (uint32_t i = 0; i < ws->count; i++) {
            app_notify_snooze(ws->apps[i], is_dnd ? 0u : 60u);
            ws->apps[i]->needs_redraw = true;
        }
        break;
    }
    case OS_NOTIFY_ACTION_OPEN_TARGET: {
        SDL_ShowWindow(ws->window);
        SDL_RaiseWindow(ws->window);
        OsNotifyTarget target = {0};
        if (os_notify_take_target(ws->os, &target) && target.channel_id != 0) {
            app_jump_to_message(ws->apps[ws->active], target.channel_id, target.message_id);
        }
        break;
    }
    case OS_NOTIFY_ACTION_QUIT:
        ws->apps[ws->active]->should_quit = true;
        break;
    case OS_NOTIFY_ACTION_NONE:
        break;
    }
}

// The Dock badge: unread mentions and direct messages across workspaces.
static void ws_update_badge(Workspaces *ws) {
    uint64_t total = 0;
    for (uint32_t i = 0; i < ws->count; i++) {
        if (ws->apps[i]->prefs.notify_badge) {
            total += app_notify_badge_count(ws->apps[i]);
        }
    }
    uint32_t badge = (total > UINT32_MAX) ? UINT32_MAX : (uint32_t)total;
    if (badge != ws->last_badge) {
        ws->last_badge = badge;
        os_notify_set_badge(ws->os, badge);
    }
}

void workspaces_tick(Workspaces *ws, int64_t now_ms) {
    if (ws->os != NULL && ws->count > 0) {
        OsNotifyAction action = os_notify_poll(ws->os);
        while (action != OS_NOTIFY_ACTION_NONE) {
            ws_apply_tray(ws, action);
            action = os_notify_poll(ws->os);
        }
        ws_update_badge(ws);
    }
    for (uint32_t i = 0; i < ws->count; i++) {
        app_account_tick(ws->apps[i], now_ms);
        app_prod_tick(ws->apps[i], now_ms);
        app_channels_tick(ws->apps[i], now_ms);
        if (i != ws->active && ws->apps[i]->needs_redraw) {
            ws->apps[i]->needs_redraw = false;  // Not drawn.
        }
    }
}

void workspaces_open_link(Workspaces *ws, StrSlice uri, Arena *frame) {
    if (ws->count == 0) {
        return;
    }
    // Drops and OS URL events may end with a newline; nothing else is trimmed.
    while (uri.len > 0 && (uri.ptr[uri.len - 1u] == '\n' || uri.ptr[uri.len - 1u] == '\r')) {
        uri.len--;
    }
    Permalink link = {0};
    if (permalink_parse(uri, &link) != ERR_OK) {
        app_notice(ws->apps[ws->active], "Ignored an invalid clack:// link.");
        return;
    }
    for (uint32_t i = 0; i < ws->count; i++) {
        if (app_permalink_is_ours(ws->apps[i], &link)) {
            ws_switch(ws, i, frame);
            app_open_permalink(ws->apps[i], &link);
            return;
        }
    }
    app_notice(ws->apps[ws->active], "Ignored a link to a hub that is not set up in this window.");
}

void workspaces_handle_event(Workspaces *ws, const SDL_Event *event, Arena *frame) {
    if (ws->count == 0 || ws_handle_switch_key(ws, event, frame)) {
        return;
    }
    // Part 14A: a dropped clack:// link (or, on macOS, the URL handler,
    // which SDL delivers as a dropped file) is a permalink, never a path.
    bool is_drop = event->type == SDL_EVENT_DROP_TEXT || event->type == SDL_EVENT_DROP_FILE;
    if (is_drop && event->drop.data != NULL && permalink_has_scheme(str_from_cstr(event->drop.data))) {
        workspaces_open_link(ws, str_from_cstr(event->drop.data), frame);
        return;
    }
    if (event->type == app_media_user_event_type()) {
        for (uint32_t i = 0; i < ws->count; i++) {
            if (app_media_event_is_for(ws->apps[i], event)) {
                app_handle_sdl_event(ws->apps[i], event);
                return;
            }
        }
        app_media_drop_user_event(event);
        return;
    }
    app_handle_sdl_event(ws->apps[ws->active], event);
}

// ===========================================================================
// Update: rail clicks, "+", closing, recording identities, the rail model
// ===========================================================================

static void ws_save_list(Workspaces *ws) {
    if (ws->list_path[0] == '\0') {
        return;
    }
    ErrCode err = workspace_list_save(ws->list_path, &ws->list);
    if (err != ERR_OK) {
        LOG_WARN("could not save the workspace list: %s", err_str(err));
    }
}

static bool ws_entry_from_app(const AppState *app, WorkspaceEntry *out) {
    WorkspaceEntry e = {0};
    memcpy(e.user_name, app->config.user_name, sizeof(e.user_name));
    memcpy(e.host, app->config.server_host, sizeof(e.host));
    e.port = app->config.server_port;
    e.use_tls = app->config.use_tls;
    e.user_id = app->self_user_id;
    memcpy(e.name, app->workspace.name, sizeof(e.name));
    if (!workspace_identity_from_fingerprint(app->account.hub_fingerprint, e.identity_hex)) {
        return false;
    }
    *out = e;
    return workspace_entry_is_valid(&e);
}

// A signed-in workspace joins the saved list (or updates its name there).
static void ws_record(Workspaces *ws, uint32_t index) {
    AppState *app = ws->apps[index];
    bool is_signed_in = app->has_account && app->conn_status == CONN_STATUS_ONLINE && app->self_user_id != 0 &&
                        app->account.has_hub_identity && !app->config.has_explicit_db;
    WorkspaceEntry entry = {0};
    if (!is_signed_in || !ws_entry_from_app(app, &entry)) {
        return;
    }
    int32_t at = workspace_list_find_endpoint(&ws->list, entry.user_name, entry.host, entry.port);
    if (ws->is_listed[index] && at < 0) {
        return;  // Refused once (a duplicate): not retried.
    }
    if (ws->is_listed[index] && strcmp(ws->list.entries[at].name, entry.name) == 0 &&
        ws->list.entries[at].use_tls == entry.use_tls) {
        return;  // Nothing new.
    }
    uint32_t saved_at = 0;
    ErrCode err = workspace_list_upsert(&ws->list, &entry, &saved_at);
    ws->is_listed[index] = true;  // Decided either way; not retried every frame.
    if (err == ERR_ALREADY_EXISTS) {
        // The same account through a second address: one session is enough.
        app_notice(ws->apps[ws->active], "That account is already one of your workspaces.");
        if (app->is_added_workspace) {
            app->wants_close_workspace = true;
        }
        return;
    }
    if (err != ERR_OK) {
        LOG_WARN("could not record the workspace: %s", err_str(err));
        return;
    }
    ws_save_list(ws);
    if (index == ws->active) {
        ws_update_title(ws);  // The workspace's name may have arrived.
    }
}

static void ws_add(Workspaces *ws) {
    AppConfig config = ws->base;
    ErrCode err = ws_open_session(ws, &config, true);
    if (err != ERR_OK) {
        app_notice(ws->apps[ws->active], "Could not add a workspace (%s).", err_str(err));
        return;
    }
    AppState *app = ws->apps[ws->count - 1u];
    snprintf(app->modal_error, sizeof(app->modal_error), "%s",
             "Add a workspace: enter its server (or paste a clack://invite link). Esc cancels.");
    ws->apps[ws->active]->needs_redraw = true;
}

static ConnStatusDot ws_dot(const AppState *app) {
    switch (app->conn_status) {
    case CONN_STATUS_ONLINE:         return STATUS_DOT_ONLINE;
    case CONN_STATUS_CONNECTING:
    case CONN_STATUS_AUTHENTICATING: return STATUS_DOT_CONNECTING;
    case CONN_STATUS_REFUSED:        return STATUS_DOT_ERROR;
    case CONN_STATUS_SIGNED_OUT:     return STATUS_DOT_OFFLINE;
    }
    return STATUS_DOT_OFFLINE;
}

static void ws_fill_rail(Workspaces *ws) {
    ActivityRail rail = {0};
    for (uint32_t i = 0; i < ws->count; i++) {
        const AppState *app = ws->apps[i];
        ActivityTile *tile = &rail.tiles[i];
        workspace_initials(app->workspace.name, app->config.server_host, tile->initials);
        memcpy(tile->name, app->workspace.name, sizeof(tile->name));
        tile->status = ws_dot(app);
        tile->unread = app_unread_total(app);
    }
    rail.count = ws->count;
    rail.active = ws->active;
    rail.can_add = ws->count < APP_MAX_WORKSPACES;
    ws->apps[ws->active]->rail = rail;
}

static void ws_apply_requests(Workspaces *ws, Arena *frame) {
    AppState *active = ws->apps[ws->active];
    uint32_t requested = active->requested_workspace;
    bool wants_add = active->wants_add_workspace;
    active->requested_workspace = 0;
    active->wants_add_workspace = false;
    for (uint32_t i = ws->count; i > 0; i--) {
        uint32_t index = i - 1u;
        if (ws->apps[index]->wants_close_workspace && ws->count > 1) {
            bool was_active = index == ws->active;
            ws_close_session(ws, index);
            if (was_active) {
                ws->active = (ws->active < ws->count) ? ws->active : ws->count - 1u;
                ws->apps[ws->active]->needs_redraw = true;
                chat_feed_forget_layout();
                ws_update_title(ws);
            }
        }
    }
    if (wants_add && ws->count < APP_MAX_WORKSPACES) {
        ws_add(ws);
        ws_switch(ws, ws->count - 1u, frame);
    } else if (requested > 0) {
        ws_switch(ws, requested - 1u, frame);
    }
}

void workspaces_update(Workspaces *ws, Arena *frame) {
    if (ws->count == 0) {
        return;
    }
    ws_apply_requests(ws, frame);
    for (uint32_t i = 0; i < ws->count; i++) {
        ws_record(ws, i);
    }
    ws_fill_rail(ws);
}
