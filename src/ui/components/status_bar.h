#ifndef CLACK_UI_COMPONENTS_STATUS_BAR_H
#define CLACK_UI_COMPONENTS_STATUS_BAR_H

#include "core/arena.h"
#include "ui/app.h"

// Top bar: connection state, peer name, safety code and local identity.
void status_bar_layout(const AppState *state, Arena *frame);

#endif
