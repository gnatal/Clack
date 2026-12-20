#ifndef CLACK_UI_COMPONENTS_PROFILE_PANEL_H
#define CLACK_UI_COMPONENTS_PROFILE_PANEL_H

#include "core/arena.h"
#include "ui/app/app.h"

#define PROFILE_PANEL_ID      "ProfilePanel"
#define PROFILE_PANEL_BODY_ID "ProfilePanelBody"

void profile_panel_layout(const AppState *state, Arena *frame);

#endif
