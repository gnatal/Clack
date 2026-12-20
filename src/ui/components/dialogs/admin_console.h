#ifndef CLACK_UI_COMPONENTS_ADMIN_CONSOLE_H
#define CLACK_UI_COMPONENTS_ADMIN_CONSOLE_H

#include "core/arena.h"
#include "ui/app/app.h"

#define ADMIN_ACTION_ID   "AdminAction"
#define ADMIN_PANEL_WIDTH 780

void admin_modal_body(const AppState *state, Arena *frame);
void report_modal_body(const AppState *state, Arena *frame);
const char *admin_modal_title(const AppState *state);

void admin_compliance_badge(const AppState *state, Arena *frame);

#endif
