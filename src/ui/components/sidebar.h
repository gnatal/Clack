#ifndef CLACK_UI_COMPONENTS_SIDEBAR_H
#define CLACK_UI_COMPONENTS_SIDEBAR_H

#include "core/arena.h"
#include "ui/app.h"

// Left pane: connection status, channel list with unread badges, "+" button.
// Rows use CLAY_IDI(SIDEBAR_ROW_ID, sidebar index) for hit testing.
#define SIDEBAR_ROW_ID          "ChannelRow"
#define SIDEBAR_NEW_CHANNEL_ID  "NewChannelButton"
#define SIDEBAR_PROFILE_ID      "ProfileButton"  // Our name at the bottom: profile settings.

void sidebar_layout(const AppState *state, Arena *frame);

#endif
