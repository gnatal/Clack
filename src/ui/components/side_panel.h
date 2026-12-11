#ifndef CLACK_UI_COMPONENTS_SIDE_PANEL_H
#define CLACK_UI_COMPONENTS_SIDE_PANEL_H

// Shared building blocks for the two side panels (channel sidebar on the
// left, member list on the right) so both have one look: the same header
// bar, section titles, row height, avatar size and presence dot.

#include "core/arena.h"
#include "core/str.h"
#include "ui/app.h"
#include "ui/clay_util.h"
#include "ui/render.h"

// Header bar, as tall as the channel header so their dividers line up:
// a bold title and, under it, a coloured dot with a dim subtitle.
void side_panel_header(StrSlice title, Clay_Color dot, StrSlice subtitle);

// Small dim section title ("CHANNELS", "ONLINE"). With a non-NULL
// button_id it gets a "+" button on the right whose id is button_id.
void side_panel_section_title(StrSlice title, const char *button_id);
// The small "+" button of a section title (Part 16: also the sidebar groups).
void side_panel_plus_button(const char *button_id);

// Row height and avatar size for one-line rows, by density.
float side_panel_row_height(const AppState *state);
float side_panel_avatar_size(const AppState *state);

// The user's avatar with their presence dot cut into its bottom-right
// corner; `ring` must be the row's background colour.
void side_panel_avatar(const AppState *state, const DirUser *user, Clay_Color ring, Arena *frame);

// A navigation row (Threads, Activity, Later...): icon, label, and a red
// count badge when `badge` > 0. `id` is used for hit testing.
void side_panel_nav_row(Clay_ElementId id, UiIconKind icon, const char *label, bool is_active, bool is_bold,
                        uint32_t badge, Arena *frame);

#endif
