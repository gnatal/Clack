#ifndef CLACK_WORKSPACES_H
#define CLACK_WORKSPACES_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/arena.h"
#include "ui/app.h"
#include "ui/workspace.h"

// Part 13: the workspaces of one window. Each is a complete AppState (its
// own transport, store, media cache and worker, directory, message window,
// E2EE and group state, drafts, outbox and keychain namespace). Only the
// active one is drawn and receives input; every one keeps its connection
// and drains its events in the background.
//
// Wiring layer (like main.c): the only place that holds several AppStates.

typedef struct {
    AppState *apps[APP_MAX_WORKSPACES];
    bool is_listed[APP_MAX_WORKSPACES];  // Its (hub identity, user id) is saved.
    uint32_t count;
    uint32_t active;
    WorkspaceList list;                  // Mirror of the "workspaces" file.
    char list_path[APP_MAX_PATH_BYTES];
    AppConfig base;                      // The command line, without an account.
    SDL_Renderer *renderer;
    SDL_Window *window;
    AppWakeFn wake_fn;
    void *wake_userdata;
    // Part 15: banners, Dock badge, tray. One per window, lent to every
    // workspace (app->notify.os); NULL when headless or unavailable.
    struct OsNotify *os;
    uint32_t last_badge;
} Workspaces;

// Opens the saved workspaces, or the one account in `config` when the
// command line names one (--name, --server, --db) or nothing is saved yet.
ErrCode workspaces_open(Workspaces *ws, const AppConfig *config, bool is_explicit_account, SDL_Window *window,
                        SDL_Renderer *renderer, AppWakeFn wake_fn, void *wake_userdata);
void workspaces_close(Workspaces *ws);

AppState *workspaces_active(Workspaces *ws);

// Drains every workspace's queues. Background traffic that changes the
// Activity Bar (unread, status) asks the active one to redraw.
void workspaces_drain(Workspaces *ws);
bool workspaces_has_backlog(const Workspaces *ws);
bool workspaces_should_quit(const Workspaces *ws);

// Routes an SDL event: Cmd/Ctrl+1..9 switches; file dialog results go to the
// workspace that asked; everything else to the active one.
void workspaces_handle_event(Workspaces *ws, const SDL_Event *event, Arena *frame);

// After input and events: applies rail clicks, "+", closes, records newly
// signed-in workspaces, and fills the active workspace's rail model.
void workspaces_update(Workspaces *ws, Arena *frame);

// Part 14A: monotonic deadline (SDL_GetTicks ms) of the soonest typing
// expiry or coalesced read cursor in any workspace; -1 when idle.
int64_t workspaces_next_deadline_ms(const Workspaces *ws);
void workspaces_tick(Workspaces *ws, int64_t now_ms);
// Opens a clack:// permalink in the workspace whose pinned hub fingerprint
// it names, switching to it. Malformed links and unknown hubs are refused
// with a notice: nothing connects, joins or sends because of a link.
void workspaces_open_link(Workspaces *ws, StrSlice uri, Arena *frame);

#endif
