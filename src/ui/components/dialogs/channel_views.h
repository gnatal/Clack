#ifndef CLACK_UI_COMPONENTS_CHANNEL_VIEWS_H
#define CLACK_UI_COMPONENTS_CHANNEL_VIEWS_H

#include "core/arena.h"
#include "ui/app/app.h"

#define CHANNEL_ACTION_ID "ChanAction"

void channel_modal_body(const AppState *state, Arena *frame);
const char *channel_modal_title(const AppState *state);

void channel_header_part16_buttons(const AppState *state, const DirChannel *channel, Arena *frame);
void channel_bookmarks_bar_layout(const AppState *state, Arena *frame);
void channel_action_button(ChannelAction action, uint32_t param, const char *label, bool is_selected);

#endif
