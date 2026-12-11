#include "ui/components/icon.h"

#include <stdalign.h>

#include "ui/clay_util.h"
#include "ui/theme.h"

void icon_view(UiIconKind kind, float side, Clay_Color color, Arena *frame) {
    UiCustom *custom = arena_alloc(frame, sizeof(UiCustom), alignof(UiCustom));
    if (custom == NULL) {
        return;
    }
    *custom = (UiCustom){.kind = UI_CUSTOM_ICON};
    custom->data.icon.kind = kind;
    custom->data.icon.color = color;
    CLAY({
        .layout = {.sizing = {CLAY_SIZING_FIXED(side), CLAY_SIZING_FIXED(side)}},
        .custom = {.customData = custom},
    }) {}
}

void icon_button(Clay_ElementId id, UiIconKind kind, float diameter, bool is_primary, Arena *frame) {
    CLAY({.id = id}) {
        bool is_hovered = Clay_Hovered();
        Clay_Color idle = is_primary ? THEME_BUTTON : THEME_ICON_BUTTON;
        Clay_Color hover = is_primary ? THEME_BUTTON_HOVER : THEME_ICON_BUTTON_HOVER;
        CLAY({
            .layout = {
                .sizing = {CLAY_SIZING_FIXED(diameter), CLAY_SIZING_FIXED(diameter)},
                .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER},
            },
            .backgroundColor = is_hovered ? hover : idle,
            .cornerRadius = CLAY_CORNER_RADIUS(diameter / 2.0f),
        }) {
            icon_view(kind, diameter * 0.5f, THEME_TEXT, frame);
        }
    }
}

static void icon_tool_tooltip(StrSlice text, bool is_above) {
    Clay_FloatingAttachPoints below = {.element = CLAY_ATTACH_POINT_CENTER_TOP,
                                       .parent = CLAY_ATTACH_POINT_CENTER_BOTTOM};
    Clay_FloatingAttachPoints above = {.element = CLAY_ATTACH_POINT_CENTER_BOTTOM,
                                       .parent = CLAY_ATTACH_POINT_CENTER_TOP};
    CLAY({
        .layout = {.padding = {8, 8, 4, 4}},
        .backgroundColor = THEME_MODAL,
        .cornerRadius = CLAY_CORNER_RADIUS(5),
        .border = {.color = THEME_DIVIDER, .width = CLAY_BORDER_OUTSIDE(1)},
        .floating = {.attachTo = CLAY_ATTACH_TO_PARENT, .zIndex = 30,
                     .offset = {0, is_above ? -6.0f : 6.0f},
                     .attachPoints = is_above ? above : below,
                     .pointerCaptureMode = CLAY_POINTER_CAPTURE_MODE_PASSTHROUGH},
    }) {
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

void icon_tool(Clay_ElementId id, const IconTool *tool, Arena *frame) {
    bool is_hover = Clay_PointerOver(id);
    Clay_Color bg = {0, 0, 0, 0};
    if (tool->is_active) {
        bg = THEME_ROW_ACTIVE;
    } else if (is_hover) {
        bg = THEME_ROW_HOVER;
    }
    Clay_Color fg = tool->is_active ? THEME_ROW_ACTIVE_TEXT : (is_hover ? THEME_TEXT : THEME_TEXT_DIM);
    CLAY({
        .id = id,
        .layout = {.sizing = {.height = CLAY_SIZING_FIXED(28)}, .padding = {6, 6, 0, 0}, .childGap = 5,
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = bg,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(tool->icon, 16.0f, fg, frame);
        if (tool->text.len > 0) {
            CLAY_TEXT(clay_str(tool->text), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = fg,
                .wrapMode = CLAY_TEXT_WRAP_NONE,
            }));
        }
        if (is_hover && tool->tooltip.len > 0) {
            icon_tool_tooltip(tool->tooltip, tool->is_tip_above);
        }
    }
}
