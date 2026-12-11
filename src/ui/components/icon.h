#ifndef CLACK_UI_COMPONENTS_ICON_H
#define CLACK_UI_COMPONENTS_ICON_H

#include "clay.h"
#include "core/arena.h"
#include "core/str.h"
#include "ui/render.h"

// A side x side vector icon (render.h draws it). Allocates its payload from
// `frame`; draws nothing when the frame arena is full.
void icon_view(UiIconKind kind, float side, Clay_Color color, Arena *frame);

// A round button holding an icon. `id` is used for hit testing; is_primary
// picks the accent color, otherwise a quiet translucent disc.
void icon_button(Clay_ElementId id, UiIconKind kind, float diameter, bool is_primary, Arena *frame);

// A bare icon control for panels and headers (no filled button): the icon,
// optional short text after it (a count, or a word like "Invite"), a hover
// highlight, and a tooltip naming the action while the pointer is over it.
// Strings must live until the frame is drawn (literals or frame arena).
typedef struct {
    UiIconKind icon;
    StrSlice text;      // Shown next to the icon; may be empty.
    StrSlice tooltip;   // Shown on hover; may be empty.
    bool is_active;     // Toggled on / panel open.
    bool is_tip_above;  // For controls at the bottom of the window.
} IconTool;

void icon_tool(Clay_ElementId id, const IconTool *tool, Arena *frame);

#endif
