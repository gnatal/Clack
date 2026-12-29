#include "ui/components/navigation/cache_replaced_banner.h"

#include "core/i18n.h"
#include "ui/components/widgets/icon.h"
#include "ui/render/clay_util.h"
#include "ui/theme/theme.h"

static void cache_replaced_dismiss(Arena *frame) {
    Clay_ElementId id = CLAY_ID(CACHE_REPLACED_DISMISS_ID);
    Clay_Color fg = {255, 255, 255, 255};
    CLAY({
        .id = id,
        .layout = {.padding = {8, 8, 4, 4}, .childGap = 6,
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = Clay_PointerOver(id) ? (Clay_Color){140, 92, 24, 255} : (Clay_Color){0},
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        icon_view(UI_ICON_CLOSE, 14.0f, fg, frame);
        CLAY_TEXT(clay_str(str_from_cstr(TR("Dismiss"))), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = fg,
            .wrapMode = CLAY_TEXT_WRAP_NONE,
        }));
    }
}

void cache_replaced_banner_layout(const AppState *state, Arena *frame) {
    if (!state->is_cache_replaced_notice_shown) {
        return;
    }
    const char *message = TR("The message history on this device was replaced by an older copy. Clack set that copy "
                             "aside and is loading your messages from the server again. Drafts and unsent messages "
                             "may be missing.");
    Clay_Color fg = {255, 255, 255, 255};
    CLAY({
        .id = CLAY_ID(CACHE_REPLACED_BANNER_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_S, THEME_PAD_S},
            .childGap = THEME_PAD_M,
            .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
        },
        .backgroundColor = {112, 72, 16, 255},
        .border = {.color = THEME_STATUS_WAIT, .width = {.bottom = 1}},
    }) {
        icon_view(UI_ICON_SHIELD, 16.0f, fg, frame);
        CLAY({.layout = {.sizing = {.width = CLAY_SIZING_GROW(0)}}}) {
            CLAY_TEXT(clay_str(str_from_cstr(message)), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL_BOLD,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = fg,
            }));
        }
        cache_replaced_dismiss(frame);
    }
}
