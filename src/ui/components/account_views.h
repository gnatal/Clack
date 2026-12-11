#ifndef CLACK_UI_COMPONENTS_ACCOUNT_VIEWS_H
#define CLACK_UI_COMPONENTS_ACCOUNT_VIEWS_H

#include "core/arena.h"
#include "ui/app.h"

// Part 15 screens: the status dialog, profile cards, device linking, a
// channel's notification settings, the Notifications and Security tabs,
// the Activity view, and the composer's @/# suggestions.
//
// Every button is CLAY_IDI(ACCOUNT_ACTION_ID, account_action_index(...)).
#define ACCOUNT_ACTION_ID   "AcctAction"
#define ACCOUNT_USER_ID     "AcctUser"   // CLAY_IDI(.., Directory user index): open their card.

// Body of MODAL_STATUS / MODAL_USER_CARD / MODAL_DEVICE_LINK /
// MODAL_CHANNEL_NOTIFY (inside modals.c's panel).
void account_modal_body(const AppState *state, Arena *frame);
const char *account_modal_title(const AppState *state);
const char *account_modal_submit_label(const AppState *state);  // NULL: no Submit button.

// Settings tabs (inside settings_modal.c's scroll pane).
void account_settings_profile_extras(const AppState *state, Arena *frame);
void account_settings_notifications(const AppState *state, Arena *frame);
void account_settings_security(const AppState *state, Arena *frame);

// The Activity view (replaces the chat pane while open).
void account_activity_view(const AppState *state, Arena *frame);
// The sidebar's "Activity" row with its unread badge.
void account_sidebar_activity_row(const AppState *state, Arena *frame);
// A presence dot colour for a user (green, amber, red, grey).
Clay_Color account_presence_color(ProtoPresence presence);
// The header's notification-settings button for the open channel.
void account_header_notify_button(const AppState *state, const DirChannel *channel, Arena *frame);
// Floating @/# suggestions above the composer.
void account_mention_popup(const AppState *state, Arena *frame);

#endif
