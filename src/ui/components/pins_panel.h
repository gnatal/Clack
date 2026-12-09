#ifndef CLACK_UI_COMPONENTS_PINS_PANEL_H
#define CLACK_UI_COMPONENTS_PINS_PANEL_H

#include "core/arena.h"
#include "ui/app.h"

// Part 14A: the Pinned Messages side panel for the active channel or DM,
// newest pin first, each with "Jump" and "Unpin".
#define PINS_PANEL_ID        "PinsPanel"
#define PINS_PANEL_CLOSE_ID  "PinsPanelClose"
#define PINS_PANEL_JUMP_ID   "PinsPanelJump"   // CLAY_IDI(.., AppProductivity.pin_rows index)
#define PINS_PANEL_UNPIN_ID  "PinsPanelUnpin"  // CLAY_IDI(.., AppProductivity.pin_rows index)

void pins_panel_layout(const AppState *state, Arena *frame);

#endif
