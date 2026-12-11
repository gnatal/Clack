#ifndef CLACK_UI_COMPONENTS_CHANNEL_VIEWS_H
#define CLACK_UI_COMPONENTS_CHANNEL_VIEWS_H

#include "core/arena.h"
#include "ui/app.h"

// Part 16 screens: the channel browser, channel details, group DMs, guest
// invites, sidebar sections, the bookmarks bar and the channel's canvases
// and lists.
//
// Every button is CLAY_IDI(CHANNEL_ACTION_ID, channel_action_index(...)).
#define CHANNEL_ACTION_ID "ChanAction"

// Body of MODAL_CHANNELS (inside modals.c's panel): draws its own fields.
void channel_modal_body(const AppState *state, Arena *frame);
const char *channel_modal_title(const AppState *state);

// Header buttons for the open channel: star, details, documents.
void channel_header_part16_buttons(const AppState *state, const DirChannel *channel, Arena *frame);
// The bookmarks bar under the header (only when it has items, or a "+").
void channel_bookmarks_bar_layout(const AppState *state, Arena *frame);
// A small button with a channel action (sidebar group headers and controls).
void channel_action_button(ChannelAction action, uint32_t param, const char *label, bool is_selected);

#endif
