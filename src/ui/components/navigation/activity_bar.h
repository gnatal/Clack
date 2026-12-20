#ifndef CLACK_UI_COMPONENTS_ACTIVITY_BAR_H
#define CLACK_UI_COMPONENTS_ACTIVITY_BAR_H

#include "core/arena.h"
#include "ui/app/app.h"

#define ACTIVITY_BAR_TILE_ID "WorkspaceTile"
#define ACTIVITY_BAR_ADD_ID  "WorkspaceAdd"
#define ACTIVITY_BAR_USER_ID "WorkspaceUser"
#define ACTIVITY_BAR_WIDTH   56

void activity_bar_layout(const AppState *state, Arena *frame);

#endif
