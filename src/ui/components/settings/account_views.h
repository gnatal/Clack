#ifndef CLACK_UI_COMPONENTS_ACCOUNT_VIEWS_H
#define CLACK_UI_COMPONENTS_ACCOUNT_VIEWS_H

#include "core/arena.h"
#include "ui/app/app.h"

#define ACCOUNT_ACTION_ID   "AcctAction"
#define ACCOUNT_USER_ID     "AcctUser"

void account_modal_body(const AppState *state, Arena *frame);
const char *account_modal_title(const AppState *state);
const char *account_modal_submit_label(const AppState *state);

void account_settings_profile_extras(const AppState *state, Arena *frame);
void account_settings_notifications(const AppState *state, Arena *frame);
void account_settings_security(const AppState *state, Arena *frame);

void account_activity_view(const AppState *state, Arena *frame);
void account_sidebar_activity_row(const AppState *state, Arena *frame);
Clay_Color account_presence_color(ProtoPresence presence);
const char *account_presence_label(ProtoPresence presence);
void account_switch_pill(bool is_on);
void account_header_notify_button(const AppState *state, const DirChannel *channel, Arena *frame);
void account_mention_popup(const AppState *state, Arena *frame);

#endif
