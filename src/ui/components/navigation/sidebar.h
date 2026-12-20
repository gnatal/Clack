#ifndef CLACK_UI_COMPONENTS_SIDEBAR_H
#define CLACK_UI_COMPONENTS_SIDEBAR_H

#include "core/arena.h"
#include "ui/app/app.h"

#define SIDEBAR_THREADS_ID      "SidebarThreads"
#define SIDEBAR_UNREADS_ID      "SidebarUnreads"
#define SIDEBAR_LATER_ID        "SidebarLater"
#define SIDEBAR_SCHEDULED_ID    "SidebarSched"
#define SIDEBAR_ROW_ID          "ChannelRow"
#define SIDEBAR_NEW_CHANNEL_ID  "NewChannelButton"
#define SIDEBAR_NEW_DM_ID       "NewDmButton"
#define SIDEBAR_PROFILE_ID      "ProfileButton"
#define SIDEBAR_SETTINGS_ID     "SettingsButton"

void sidebar_layout(const AppState *state, Arena *frame);

#endif
