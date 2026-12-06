#ifndef CLACK_UI_COMPONENTS_CHAT_FEED_H
#define CLACK_UI_COMPONENTS_CHAT_FEED_H

#include "core/arena.h"
#include "ui/app.h"

#define CHAT_FEED_ID     "ChatFeed"
#define CHAT_FEED_ROW_ID "MsgRow"  // CLAY_IDI(.., window index)

// Virtualized, scrollable message list for the loaded MessageWindow.
// Consecutive messages from the same author within a few minutes share one
// name/time header. Also implements the ui_feed_* functions of view.h.
void chat_feed_layout(const AppState *state, Arena *frame);

#endif
