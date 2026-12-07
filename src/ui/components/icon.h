#ifndef CLACK_UI_COMPONENTS_ICON_H
#define CLACK_UI_COMPONENTS_ICON_H

#include "clay.h"
#include "core/arena.h"
#include "ui/render.h"

// A side x side vector icon (render.h draws it). Allocates its payload from
// `frame`; draws nothing when the frame arena is full.
void icon_view(UiIconKind kind, float side, Clay_Color color, Arena *frame);

// A round button holding an icon. `id` is used for hit testing; is_primary
// picks the accent color, otherwise a quiet translucent disc.
void icon_button(Clay_ElementId id, UiIconKind kind, float diameter, bool is_primary, Arena *frame);

#endif
