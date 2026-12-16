#ifndef CLACK_UI_COMPONENTS_ADMIN_CONSOLE_H
#define CLACK_UI_COMPONENTS_ADMIN_CONSOLE_H

#include "core/arena.h"
#include "ui/app.h"

// Part 21: the in-app Admin Console (MODAL_ADMIN), the Report Message
// dialog (MODAL_REPORT) and the compliance shield badge.
//
// Every control is CLAY_IDI(ADMIN_ACTION_ID, admin_action_index(...)).
#define ADMIN_ACTION_ID   "AdminAction"
#define ADMIN_PANEL_WIDTH 780

// Bodies inside modals.c's panel; they draw their own fields.
void admin_modal_body(const AppState *state, Arena *frame);
void report_modal_body(const AppState *state, Arena *frame);
const char *admin_modal_title(const AppState *state);

// A permanent badge for every channel header while the workspace can
// recover content (legal hold / EKM), or its policy did not verify.
void admin_compliance_badge(const AppState *state, Arena *frame);

#endif
