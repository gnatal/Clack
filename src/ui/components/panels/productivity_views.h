#ifndef CLACK_UI_COMPONENTS_PRODUCTIVITY_VIEWS_H
#define CLACK_UI_COMPONENTS_PRODUCTIVITY_VIEWS_H

#include "core/arena.h"
#include "ui/app/app.h"

#define PROD_LATER_TAB_ID           "LaterTab"
#define PROD_BOOKMARK_JUMP_ID       "LaterJump"
#define PROD_BOOKMARK_STATUS_ID     "LaterStatus"
#define PROD_BOOKMARK_REMOVE_ID     "LaterRemove"
#define PROD_REMINDER_SNOOZE_ID     "ReminderSnooze"
#define PROD_REMINDER_COMPLETE_ID   "ReminderDone"
#define PROD_REMINDER_RESTORE_ID    "ReminderRestore"
#define PROD_REMINDER_REMOVE_ID     "ReminderRemove"
#define PROD_REMINDER_JUMP_ID       "ReminderJump"
#define PROD_SCHEDULED_EDIT_ID      "SchedEdit"
#define PROD_SCHEDULED_SEND_NOW_ID  "SchedSendNow"
#define PROD_SCHEDULED_CANCEL_ID    "SchedCancel"

void ui_reminder_banner(const AppState *state, Arena *frame);

void prod_view_header(const char *title, StrSlice subtitle);
void ui_later_view_layout(const AppState *state, Arena *frame);
void ui_scheduled_view_layout(const AppState *state, Arena *frame);

#endif
