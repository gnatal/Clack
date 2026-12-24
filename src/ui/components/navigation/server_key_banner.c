#include "ui/components/navigation/server_key_banner.h"

#include "ui/render/clay_util.h"
#include "ui/theme/theme.h"

void server_key_banner_layout(const AppState *state) {
    if (!state->account.is_hub_key_changed) {
        return;
    }
    CLAY({
        .id = CLAY_ID(SERVER_KEY_BANNER_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_L, THEME_PAD_L, THEME_PAD_S, THEME_PAD_S},
        },
        .backgroundColor = {120, 32, 36, 255},
        .border = {.color = THEME_STATUS_ERROR, .width = {.bottom = 1}},
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(app_auth_hub_key_warning())), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL_BOLD,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = {255, 255, 255, 255},
        }));
    }
}
