#include "ui/components/chat/key_change_notice.h"

#include "ui/render/clay_util.h"
#include "ui/theme/theme.h"

void key_change_notice_layout(const AppState *state, const DirChannel *channel) {
    const char *reason = app_e2ee_send_block_reason(state, channel);
    if (reason == NULL) {
        return;
    }
    CLAY({
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
            .padding = {THEME_PAD_S, THEME_PAD_S, 4, 4},
        },
        .cornerRadius = CLAY_CORNER_RADIUS(6),
        .border = {.color = THEME_STATUS_ERROR, .width = CLAY_BORDER_OUTSIDE(1)},
    }) {
        CLAY_TEXT(clay_str(str_from_cstr(reason)), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_SMALL,
            .fontSize = FONT_SIZE_SMALL,
            .textColor = THEME_TEXT,
        }));
    }
}
