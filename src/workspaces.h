#ifndef CLACK_WORKSPACES_H
#define CLACK_WORKSPACES_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/arena.h"
#include "ui/app/app.h"
#include "ui/model/settings/workspace.h"

typedef struct {
    AppState *apps[APP_MAX_WORKSPACES];
    bool is_listed[APP_MAX_WORKSPACES];
    uint32_t count;
    uint32_t active;
    WorkspaceList list;
    char list_path[APP_MAX_PATH_BYTES];
    AppConfig base;
    SDL_Renderer *renderer;
    SDL_Window *window;
    AppWakeFn wake_fn;
    void *wake_userdata;
    struct OsNotify *os;
    uint32_t last_badge;
} Workspaces;

ErrCode workspaces_open(Workspaces *ws, const AppConfig *config, bool is_explicit_account, SDL_Window *window,
                        SDL_Renderer *renderer, AppWakeFn wake_fn, void *wake_userdata);
void workspaces_close(Workspaces *ws);

AppState *workspaces_active(Workspaces *ws);

void workspaces_drain(Workspaces *ws);
bool workspaces_has_backlog(const Workspaces *ws);
bool workspaces_needs_display_on(const Workspaces *ws);
bool workspaces_should_quit(const Workspaces *ws);

void workspaces_handle_event(Workspaces *ws, const SDL_Event *event, Arena *frame);

void workspaces_update(Workspaces *ws, Arena *frame);

int64_t workspaces_next_deadline_ms(const Workspaces *ws);
void workspaces_tick(Workspaces *ws, int64_t now_ms);
void workspaces_open_link(Workspaces *ws, StrSlice uri, Arena *frame);

#endif
