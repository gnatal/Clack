#include "ui/view.h"

#include <stdarg.h>
#include <stdio.h>

#include "ui/components/chat_feed.h"
#include "ui/components/input_bar.h"
#include "ui/components/status_bar.h"
#include "ui/theme.h"

// Keeps auto-scroll on when the user is within this distance of the bottom.
#define FEED_BOTTOM_SLACK 24.0f

StrSlice ui_frame_format(Arena *frame, const char *fmt, ...) {
    StrSlice empty = {0};
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(args);
        return empty;
    }
    char *buf = arena_alloc(frame, (size_t)needed + 1, 1);
    if (buf == NULL) {
        va_end(args);
        return empty;
    }
    vsnprintf(buf, (size_t)needed + 1, fmt, args);
    va_end(args);
    return str_make(buf, (size_t)needed);
}

Clay_RenderCommandArray ui_build_layout(const AppState *state, Arena *frame) {
    Clay_BeginLayout();
    CLAY({
        .id = CLAY_ID("Root"),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .backgroundColor = THEME_BG,
    }) {
        status_bar_layout(state, frame);
        chat_feed_layout(state, frame);
        input_bar_layout(state, frame);
    }
    return Clay_EndLayout();
}

static float ui_feed_max_scroll(Clay_ScrollContainerData *data) {
    float max_scroll = data->contentDimensions.height - data->scrollContainerDimensions.height;
    return (max_scroll > 0.0f) ? max_scroll : 0.0f;
}

bool ui_feed_is_at_bottom(void) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(Clay_GetElementId(CLAY_STRING(CHAT_FEED_ID)));
    if (!data.found || data.scrollPosition == NULL) {
        return true;
    }
    // Clay scroll positions are negative offsets (content moves up).
    return -data.scrollPosition->y >= ui_feed_max_scroll(&data) - FEED_BOTTOM_SLACK;
}

void ui_feed_scroll_to_bottom(void) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(Clay_GetElementId(CLAY_STRING(CHAT_FEED_ID)));
    if (!data.found || data.scrollPosition == NULL) {
        return;
    }
    data.scrollPosition->y = -ui_feed_max_scroll(&data);
}
