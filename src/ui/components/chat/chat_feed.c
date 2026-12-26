#include "ui/components/chat/chat_feed_internal.h"

#include <math.h>
#include <stdalign.h>

#include "ui/model/personal/receipts.h"
#include "ui/model/personal/unread.h"
#include "ui/render/view.h"
#include "ui/model/layout/virtual_list.h"

#define GROUP_WINDOW_MS (5 * 60 * 1000)
#define FEED_OVERSCAN   400.0f
#define FEED_DEFAULT_WIDTH    600.0f
#define FEED_DEFAULT_VIEWPORT 2000.0f
#define FEED_EST_CHAR_WIDTH 7.6f
#define FEED_EST_LINE       20.0f
#define FEED_EST_HEADER     32.0f
#define FEED_SEEN_MAX_NAMES 4u

static FeedLastLayout g_last = {0};
static bool g_show_jump_pill = false;

Clay_ElementId chat_feed_id(void) {
    return Clay_GetElementId(CLAY_STRING(CHAT_FEED_ID));
}

float chat_feed_width(void) {
    Clay_ElementData data = Clay_GetElementData(chat_feed_id());
    if (!data.found || data.boundingBox.width <= 0.0f) {
        return FEED_DEFAULT_WIDTH;
    }
    return data.boundingBox.width;
}

float chat_feed_text_width(float feed_width) {
    return fmaxf(feed_width - 4.0f * FEED_PAD, 50.0f);
}

bool chat_feed_starts_group(const ChatMessage *prev, const ChatMessage *msg) {
    if (prev == NULL || prev->author_id != msg->author_id) {
        return true;
    }
    int64_t gap = msg->sent_at_ms - prev->sent_at_ms;
    return gap < 0 || gap > GROUP_WINDOW_MS;
}

static float chat_feed_estimate(const MessageWindow *window, const ChatMessage *msg, bool has_header,
                                float width) {
    float text_width = width - 4.0f * FEED_PAD;
    if (text_width < 50.0f) {
        text_width = 50.0f;
    }
    float height = 3.0f;
    size_t body_len = msg->body_slice.len;
    if (body_len > 0) {
        float chars_per_line = text_width / FEED_EST_CHAR_WIDTH;
        float lines = 1.0f + (float)body_len / chars_per_line;
        height += floorf(lines) * FEED_EST_LINE;
    }
    const Attachment *att = mw_msg_attachment(window, msg);
    if (att != NULL) {
        height += chat_feed_attachment_height(att, width) + ((body_len > 0) ? FEED_ROW_GAP : 0.0f);
    }
    if (msg->reaction_count > 0) {
        height += FEED_CHIP_H + FEED_ROW_GAP;
    }
    return has_header ? height + FEED_EST_HEADER : height;
}

float *chat_feed_heights(const MessageWindow *window, float width, Arena *frame) {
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
                                 : chat_feed_estimate(window, msg, chat_feed_starts_group(prev, msg), width);
    }
    return heights;
}

float chat_feed_max_scroll(Clay_ScrollContainerData *data) {
    float max_scroll = data->contentDimensions.height - data->scrollContainerDimensions.height;
    return (max_scroll > 0.0f) ? max_scroll : 0.0f;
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
    } else if (channel != NULL && channel->dm_peer_id == state->self_user_id && channel->dm_peer_id != 0) {
        text = str_from_cstr("Your own space: notes, drafts and links only you can see.");
    } else if (channel != NULL && channel->dm_peer_id != 0) {
        StrSlice title = ui_channel_title(state, channel, frame);
        text = ui_frame_format(frame, "This is the start of your conversation with %.*s.", (int)title.len,
                               title.ptr);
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

static void chat_feed_seen_by(const AppState *state, FeedMarks *marks, Arena *frame) {
    const MessageWindow *window = &state->window;
    if (!state->prefs.read_receipts || window->has_newer) {
        return;
    }
    size_t row = window->count;
    while (row > 0 && (window->items[row - 1u].author_id != state->self_user_id ||
                       mw_id_is_pending(window->items[row - 1u].id))) {
        row--;
    }
    if (row == 0) {
        return;
    }
    uint64_t ids[FEED_SEEN_MAX_NAMES + 1u];
    uint32_t n = receipts_seen_by(&state->prod.receipts, state->active_channel_id, window->items[row - 1u].id,
                                  state->self_user_id, ids, FEED_SEEN_MAX_NAMES + 1u);
    if (n == 0) {
        return;
    }
    StrSlice text = str_from_cstr("Seen by");
    for (uint32_t i = 0; i < n && i < FEED_SEEN_MAX_NAMES; i++) {
        const char *name = dir_user_label(dir_find_user(&state->dir, ids[i]));
        text = ui_frame_format(frame, "%.*s%s %s", (int)text.len, text.ptr, i == 0 ? "" : ",", name);
    }
    if (n > FEED_SEEN_MAX_NAMES) {
        text = ui_frame_format(frame, "%.*s and others", (int)text.len, text.ptr);
    }
    marks->seen_row = row - 1u;
    marks->seen_text = text;
}

static FeedMarks chat_feed_marks(const AppState *state, const float *heights, float scroll, Arena *frame) {
    FeedMarks marks = {.divider = UNREAD_NO_DIVIDER, .seen_row = SIZE_MAX};
    const MessageWindow *window = &state->window;
    if (state->prod.has_divider) {
        marks.divider = unread_divider_index(window, state->prod.divider_read_id, state->self_user_id);
        if (marks.divider != UNREAD_NO_DIVIDER) {
            float bottom = virtual_list_offset_of(heights, window->count, marks.divider) + heights[marks.divider];
            marks.show_jump_pill = bottom < scroll - FEED_PAD;
        } else {
            marks.show_jump_pill = window->has_older && state->prod.divider_read_id + 1u < mw_first_id(window);
        }
    }
    chat_feed_seen_by(state, &marks, frame);
    return marks;
}

static void chat_feed_jump_pill(void) {
    Clay_ElementId id = CLAY_ID(CHAT_FEED_JUMP_UNREAD_ID);
    CLAY({
        .id = id,
        .layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(26)},
                   .padding = {12, 12, 0, 0},
                   .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
        .backgroundColor = Clay_PointerOver(id) ? THEME_BUTTON_HOVER : THEME_STATUS_ERROR,
        .cornerRadius = CLAY_CORNER_RADIUS(13),
        .floating = {
            .attachTo = CLAY_ATTACH_TO_PARENT,
            .attachPoints = {.element = CLAY_ATTACH_POINT_CENTER_TOP, .parent = CLAY_ATTACH_POINT_CENTER_TOP},
            .offset = {0.0f, 8.0f},
            .zIndex = 3,
        },
    }) {
        CLAY_TEXT(CLAY_STRING("Jump to first unread"), chat_feed_small_text(THEME_TEXT_ON_ACCENT));
    }
}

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
    FeedMarks marks = chat_feed_marks(state, heights, scroll, frame);
    g_show_jump_pill = marks.show_jump_pill;
    chat_feed_spacer(range.top_pad);
    for (size_t i = range.first; i < range.end; i++) {
        chat_feed_message_row(state, i, width, &marks, frame);
    }
    chat_feed_spacer(range.bottom_pad);
    g_last = (FeedLastLayout){range.first, range.end, window->count, heights};
}

void chat_feed_layout(const AppState *state, Arena *frame) {
    g_last = (FeedLastLayout){0};
    g_show_jump_pill = false;
    CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {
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
        if (g_show_jump_pill) {
            chat_feed_jump_pill();
        }
    }
}

void chat_feed_forget_layout(void) {
    g_last = (FeedLastLayout){0};
}

const FeedLastLayout *chat_feed_last_layout(void) {
    return &g_last;
}
