// Virtualized message feed.
//
// Only rows overlapping the viewport (plus an overscan band) become Clay
// elements; two fixed-height spacers stand in for the rest, so a frame costs
// the same with 20 or 1000 loaded messages. Row heights come from the last
// time a row was laid out (ChatMessage.height) or, before that, an estimate.
// After each frame, ui_feed_layout_info() reports the real heights, which
// app_feed_after_layout() caches, re-laying out with an anchor when they
// differ so the content does not jump.

#include "ui/components/chat_feed.h"

#include <math.h>
#include <stdalign.h>
#include <time.h>

#include "ui/clay_util.h"
#include "ui/theme.h"
#include "ui/view.h"
#include "ui/virtual_list.h"

// Messages from the same author closer together than this share one header.
#define GROUP_WINDOW_MS (5 * 60 * 1000)
#define FEED_PAD        ((float)THEME_PAD_M)
#define FEED_OVERSCAN   400.0f
// Keeps auto-scroll on when the user is within this distance of the bottom.
#define FEED_BOTTOM_SLACK 24.0f
// Used before the first layout reports the real feed size.
#define FEED_DEFAULT_WIDTH    600.0f
#define FEED_DEFAULT_VIEWPORT 2000.0f
// Estimate inputs (points), tuned for FONT_SIZE_BODY.
#define FEED_EST_CHAR_WIDTH 7.6f
#define FEED_EST_LINE       20.0f
#define FEED_EST_HEADER     30.0f

// What the most recent layout drew: read back by ui_feed_layout_info().
typedef struct {
    size_t first;
    size_t end;
    size_t count;
    const float *heights;  // Frame arena; valid until the frame is reset.
} FeedLastLayout;

static FeedLastLayout g_last = {0};

// ===========================================================================
// Geometry
// ===========================================================================

static Clay_ElementId chat_feed_id(void) {
    return Clay_GetElementId(CLAY_STRING(CHAT_FEED_ID));
}

// Width of the feed in the previous layout (rows are measured at it).
static float chat_feed_width(void) {
    Clay_ElementData data = Clay_GetElementData(chat_feed_id());
    if (!data.found || data.boundingBox.width <= 0.0f) {
        return FEED_DEFAULT_WIDTH;
    }
    return data.boundingBox.width;
}

static bool chat_feed_starts_group(const ChatMessage *prev, const ChatMessage *msg) {
    if (prev == NULL || prev->author_id != msg->author_id) {
        return true;
    }
    int64_t gap = msg->sent_at_ms - prev->sent_at_ms;
    return gap < 0 || gap > GROUP_WINDOW_MS;
}

static float chat_feed_estimate(const ChatMessage *msg, bool has_header, float width) {
    float text_width = width - 4.0f * FEED_PAD;
    if (text_width < 50.0f) {
        text_width = 50.0f;
    }
    float chars_per_line = text_width / FEED_EST_CHAR_WIDTH;
    float lines = 1.0f + (float)msg->body.len / chars_per_line;
    float height = floorf(lines) * FEED_EST_LINE + 3.0f;
    return has_header ? height + FEED_EST_HEADER : height;
}

// Heights of every loaded row at `width`: measured where known, else estimated.
static float *chat_feed_heights(const MessageWindow *window, float width, Arena *frame) {
    size_t count = (window->count > 0) ? window->count : 1;
    float *heights = arena_alloc_array(frame, count, sizeof(float), alignof(float));
    if (heights == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < window->count; i++) {
        const ChatMessage *msg = &window->items[i];
        const ChatMessage *prev = (i > 0) ? &window->items[i - 1] : NULL;
        bool is_measured = msg->height > 0.0f && msg->height_width == width;
        heights[i] = is_measured ? msg->height
                                 : chat_feed_estimate(msg, chat_feed_starts_group(prev, msg), width);
    }
    return heights;
}

static float chat_feed_max_scroll(Clay_ScrollContainerData *data) {
    float max_scroll = data->contentDimensions.height - data->scrollContainerDimensions.height;
    return (max_scroll > 0.0f) ? max_scroll : 0.0f;
}

// ===========================================================================
// Rows
// ===========================================================================

static StrSlice chat_feed_format_time(Arena *frame, int64_t sent_at_ms) {
    // sent_at comes from the hub and is untrusted: any value must be safe.
    time_t secs = (time_t)(sent_at_ms / 1000);
    struct tm local = {0};
    if (localtime_r(&secs, &local) == NULL) {
        return str_from_cstr("--:--");
    }
    char *buf = arena_alloc(frame, 32, 1);
    if (buf == NULL) {
        return str_from_cstr("");
    }
    time_t now = time(NULL);
    struct tm today = {0};
    localtime_r(&now, &today);
    bool is_today = local.tm_year == today.tm_year && local.tm_yday == today.tm_yday;
    size_t len = strftime(buf, 32, is_today ? "%H:%M" : "%b %d, %H:%M", &local);
    return str_make(buf, len);
}

static void chat_feed_header(const AppState *state, const ChatMessage *msg, Arena *frame) {
    bool is_self = msg->author_id == state->self_user_id;
    CLAY({.layout = {.childGap = 8, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
        CLAY_TEXT(clay_str(msg->author), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BOLD,
            .fontSize = FONT_SIZE_BODY,
            .textColor = is_self ? THEME_ACCENT_SELF : THEME_ACCENT_PEER,
        }));
        StrSlice time_text = chat_feed_format_time(frame, msg->sent_at_ms);
        if (time_text.len > 0) {
            CLAY_TEXT(clay_str(time_text), CLAY_TEXT_CONFIG({
                .fontId = FONT_ID_SMALL,
                .fontSize = FONT_SIZE_SMALL,
                .textColor = THEME_TEXT_DIM,
            }));
        }
    }
}

static void chat_feed_message_row(const AppState *state, size_t index, Arena *frame) {
    const ChatMessage *msg = &state->window.items[index];
    const ChatMessage *prev = (index > 0) ? &state->window.items[index - 1] : NULL;
    bool has_header = chat_feed_starts_group(prev, msg);
    uint16_t top_pad = has_header ? 8 : 1;
    CLAY({
        .id = CLAY_IDI(CHAT_FEED_ROW_ID, (uint32_t)index),
        .layout = {
            .sizing = {.width = CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_M, THEME_PAD_M, top_pad, 2},
            .childGap = 3,
        },
        .backgroundColor = Clay_Hovered() ? THEME_ROW_HOVER : THEME_BG,
        .cornerRadius = CLAY_CORNER_RADIUS(6),
    }) {
        if (has_header) {
            chat_feed_header(state, msg, frame);
        }
        CLAY_TEXT(clay_str(msg->body), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT,
            .wrapMode = CLAY_TEXT_WRAP_WORDS,
        }));
    }
}

static void chat_feed_spacer(float height) {
    if (height > 0.0f) {
        CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(height)}}}) {}
    }
}

static void chat_feed_empty_state(const AppState *state, Arena *frame) {
    const DirChannel *channel = app_active_channel(state);
    StrSlice text = str_from_cstr("No channel open.");
    if (channel != NULL && state->is_page_pending) {
        text = str_from_cstr("Loading...");
    } else if (channel != NULL) {
        text = ui_frame_format(frame, "This is the start of #%s. Say hello!", channel->name);
    }
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
                     .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
        CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({
            .fontId = FONT_ID_BODY,
            .fontSize = FONT_SIZE_BODY,
            .textColor = THEME_TEXT_DIM,
        }));
    }
}

// Lays out only the visible band of rows between two spacers.
static void chat_feed_rows(const AppState *state, Arena *frame) {
    const MessageWindow *window = &state->window;
    float width = chat_feed_width();
    float *heights = chat_feed_heights(window, width, frame);
    if (heights == NULL) {
        return;
    }
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    float scroll = 0.0f;
    float viewport = FEED_DEFAULT_VIEWPORT;
    if (data.found && data.scrollPosition != NULL) {
        scroll = -data.scrollPosition->y;
        viewport = data.scrollContainerDimensions.height;
    }
    VirtualRange range = virtual_list_range(heights, window->count, scroll - FEED_PAD, viewport,
                                            FEED_OVERSCAN);
    chat_feed_spacer(range.top_pad);
    for (size_t i = range.first; i < range.end; i++) {
        chat_feed_message_row(state, i, frame);
    }
    chat_feed_spacer(range.bottom_pad);
    g_last = (FeedLastLayout){range.first, range.end, window->count, heights};
}

void chat_feed_layout(const AppState *state, Arena *frame) {
    g_last = (FeedLastLayout){0};
    CLAY({
        .id = CLAY_ID(CHAT_FEED_ID),
        .layout = {
            .sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
            .layoutDirection = CLAY_TOP_TO_BOTTOM,
            .padding = {THEME_PAD_M, THEME_PAD_M, THEME_PAD_M, THEME_PAD_M},
        },
        .clip = {.vertical = true, .childOffset = Clay_GetScrollOffset()},
    }) {
        if (state->window.count == 0) {
            chat_feed_empty_state(state, frame);
        } else {
            chat_feed_rows(state, frame);
        }
    }
}

// ===========================================================================
// Scrolling (view.h)
// ===========================================================================

bool ui_feed_is_at_bottom(void) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    if (!data.found || data.scrollPosition == NULL) {
        return true;
    }
    // Clay scroll positions are negative offsets (content moves up).
    return -data.scrollPosition->y >= chat_feed_max_scroll(&data) - FEED_BOTTOM_SLACK;
}

void ui_feed_scroll_to_bottom(void) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    if (data.found && data.scrollPosition != NULL) {
        data.scrollPosition->y = -chat_feed_max_scroll(&data);
    }
}

void ui_feed_scroll_by(float dy) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    if (!data.found || data.scrollPosition == NULL) {
        return;
    }
    float scroll = -data.scrollPosition->y - dy;
    float max_scroll = chat_feed_max_scroll(&data);
    if (scroll > max_scroll) {
        scroll = max_scroll;
    }
    if (scroll < 0.0f) {
        scroll = 0.0f;
    }
    data.scrollPosition->y = -scroll;
}

FeedAnchor ui_feed_capture_anchor(const AppState *state, Arena *frame) {
    FeedAnchor anchor = {0};
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    const MessageWindow *window = &state->window;
    if (!data.found || data.scrollPosition == NULL || window->count == 0) {
        return anchor;
    }
    float *heights = chat_feed_heights(window, chat_feed_width(), frame);
    if (heights == NULL) {
        return anchor;
    }
    float content_top = -data.scrollPosition->y - FEED_PAD;
    float row_top = 0.0f;
    size_t index = virtual_list_index_at(heights, window->count, content_top, &row_top);
    anchor.is_set = true;
    anchor.message_id = window->items[index].id;
    anchor.offset = row_top - content_top;
    return anchor;
}

void ui_feed_restore_anchor(const AppState *state, FeedAnchor anchor, Arena *frame) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    const MessageWindow *window = &state->window;
    int64_t index = mw_find(window, anchor.message_id);
    if (!anchor.is_set || !data.found || data.scrollPosition == NULL || index < 0) {
        return;
    }
    float *heights = chat_feed_heights(window, chat_feed_width(), frame);
    if (heights == NULL) {
        return;
    }
    float row_top = virtual_list_offset_of(heights, window->count, (size_t)index);
    float total = virtual_list_offset_of(heights, window->count, window->count) + 2.0f * FEED_PAD;
    float max_scroll = total - data.scrollContainerDimensions.height;
    float scroll = row_top - anchor.offset;
    if (scroll > max_scroll) {
        scroll = max_scroll;
    }
    if (scroll < 0.0f) {
        scroll = 0.0f;
    }
    data.scrollPosition->y = -scroll;
}

FeedLayoutInfo ui_feed_layout_info(const AppState *state, Arena *frame) {
    FeedLayoutInfo info = {0};
    if (g_last.heights == NULL || g_last.count != state->window.count || g_last.end <= g_last.first) {
        return info;
    }
    size_t n = g_last.end - g_last.first;
    float *measured = arena_alloc_array(frame, n, sizeof(float), alignof(float));
    if (measured == NULL) {
        return info;
    }
    for (size_t i = 0; i < n; i++) {
        uint32_t row = (uint32_t)(g_last.first + i);
        Clay_ElementData data = Clay_GetElementData(Clay_GetElementIdWithIndex(CLAY_STRING(CHAT_FEED_ROW_ID), row));
        measured[i] = data.found ? data.boundingBox.height : g_last.heights[row];
    }
    info.first = g_last.first;
    info.end = g_last.end;
    info.measured = measured;
    info.width = chat_feed_width();
    info.was_at_bottom = ui_feed_is_at_bottom();
    info.anchor = ui_feed_capture_anchor(state, frame);
    return info;
}
