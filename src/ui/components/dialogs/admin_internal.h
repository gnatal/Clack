#ifndef CLACK_UI_COMPONENTS_ADMIN_INTERNAL_H
#define CLACK_UI_COMPONENTS_ADMIN_INTERNAL_H

#include "ui/components/dialogs/admin_console.h"
#include "ui/render/clay_util.h"

#define AC_ROW CLAY({.layout = {.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}})

void ac_small(StrSlice text, Clay_Color color);
void ac_heading(const char *text);
void ac_link(AdminAction action, uint32_t param, const char *label, bool is_selected);
void ac_button(AdminAction action, uint32_t param, const char *label);
void ac_field(const AppState *state, uint32_t slot, const char *placeholder, Arena *frame);
void ac_row(AdminAction action, uint32_t param, bool is_selected, StrSlice title, StrSlice detail);
StrSlice ac_time(Arena *frame, int64_t ms);

void ac_apps(const AppState *state, Arena *frame);

#endif
