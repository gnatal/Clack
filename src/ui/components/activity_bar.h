#ifndef CLACK_UI_COMPONENTS_ACTIVITY_BAR_H
#define CLACK_UI_COMPONENTS_ACTIVITY_BAR_H

#include "core/arena.h"
#include "ui/app.h"

// Part 13: the VS Code-style Activity Bar at the window's left edge. One
// tile per open workspace (initials, an active indicator, a connection dot
// and an unread badge), then "+" to add a workspace. Reads only
// AppState.rail, which main.c fills in for every frame.
#define ACTIVITY_BAR_TILE_ID "WorkspaceTile"  // CLAY_IDI(.., workspace index)
#define ACTIVITY_BAR_ADD_ID  "WorkspaceAdd"
#define ACTIVITY_BAR_WIDTH   56

void activity_bar_layout(const AppState *state, Arena *frame);

#endif
