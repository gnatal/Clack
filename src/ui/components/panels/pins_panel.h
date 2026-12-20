#ifndef CLACK_UI_COMPONENTS_PINS_PANEL_H
#define CLACK_UI_COMPONENTS_PINS_PANEL_H

#include "core/arena.h"
#include "ui/app/app.h"

#define PINS_PANEL_ID        "PinsPanel"
#define PINS_PANEL_CLOSE_ID  "PinsPanelClose"
#define PINS_PANEL_JUMP_ID   "PinsPanelJump"
#define PINS_PANEL_UNPIN_ID  "PinsPanelUnpin"

void pins_panel_layout(const AppState *state, Arena *frame);

#endif
