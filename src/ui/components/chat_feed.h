#ifndef CLACK_UI_COMPONENTS_CHAT_FEED_H
#define CLACK_UI_COMPONENTS_CHAT_FEED_H

#include "core/arena.h"
#include "ui/app.h"

#define CHAT_FEED_ID "ChatFeed"

// Scrollable message list. Consecutive messages from the same author within a
// few minutes are grouped under a single name/time header.
void chat_feed_layout(const AppState *state, Arena *frame);

#endif
