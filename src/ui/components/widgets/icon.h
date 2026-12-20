#ifndef CLACK_UI_COMPONENTS_ICON_H
#define CLACK_UI_COMPONENTS_ICON_H

#include "clay.h"
#include "core/arena.h"
#include "core/str.h"
#include "ui/render/render.h"

void icon_view(UiIconKind kind, float side, Clay_Color color, Arena *frame);

void icon_button(Clay_ElementId id, UiIconKind kind, float diameter, bool is_primary, Arena *frame);

typedef struct {
    UiIconKind icon;
    StrSlice text;
    StrSlice tooltip;
    bool is_active;
    bool is_tip_above;
} IconTool;

void icon_tool(Clay_ElementId id, const IconTool *tool, Arena *frame);

#endif
