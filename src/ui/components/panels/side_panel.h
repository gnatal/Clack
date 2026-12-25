#ifndef CLACK_UI_COMPONENTS_SIDE_PANEL_H
#define CLACK_UI_COMPONENTS_SIDE_PANEL_H

#include "core/arena.h"
#include "core/str.h"
#include "ui/app/app.h"
#include "ui/render/clay_util.h"
#include "ui/render/render.h"

void side_panel_header(StrSlice title, Clay_Color dot, StrSlice subtitle);

void side_panel_section_title(StrSlice title, const char *button_id);
void side_panel_plus_button(const char *button_id);

float side_panel_row_height(const AppState *state);
float side_panel_avatar_size(const AppState *state);

void side_panel_avatar(const AppState *state, const DirUser *user, Clay_Color ring, Arena *frame);

void side_panel_badge(uint32_t count, Arena *frame);
void side_panel_nav_row(Clay_ElementId id, UiIconKind icon, const char *label, bool is_active, bool is_bold,
                        uint32_t badge, Arena *frame);

#endif
