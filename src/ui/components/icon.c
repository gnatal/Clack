#include "ui/components/icon.h"

#include <stdalign.h>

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
