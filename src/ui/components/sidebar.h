#ifndef CLACK_UI_COMPONENTS_SIDEBAR_H
#define CLACK_UI_COMPONENTS_SIDEBAR_H

#include "core/arena.h"
#include "ui/app.h"

// Left pane: connection status, channels then direct messages (unread
// badges, a "+" button each), and our profile at the bottom.
// Rows of both lists use CLAY_IDI(SIDEBAR_ROW_ID, Directory index).
#define SIDEBAR_THREADS_ID      "SidebarThreads" // Opens the Threads inbox view (Part 12).
#define SIDEBAR_UNREADS_ID      "SidebarUnreads" // Part 14A: show only channels with unreads.
#define SIDEBAR_LATER_ID        "SidebarLater"   // Part 14B: Later bookmarks & reminders.
#define SIDEBAR_SCHEDULED_ID    "SidebarSched"   // Part 14B: Scheduled messages.
#define SIDEBAR_ROW_ID          "ChannelRow"
#define SIDEBAR_NEW_CHANNEL_ID  "NewChannelButton"
#define SIDEBAR_NEW_DM_ID       "NewDmButton"
#define SIDEBAR_PROFILE_ID      "ProfileButton"  // Our name at the bottom: profile settings.
#define SIDEBAR_SETTINGS_ID     "SettingsButton" // Opens Preferences (VS Code themes & display).

void sidebar_layout(const AppState *state, Arena *frame);

#endif
