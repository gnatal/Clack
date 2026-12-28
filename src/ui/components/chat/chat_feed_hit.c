#include "ui/components/chat/chat_feed_internal.h"

#include <stdalign.h>

#include "ui/render/rich_view.h"
#include "ui/render/view.h"
#include "ui/model/layout/virtual_list.h"

#define FEED_BOTTOM_SLACK 24.0f

bool ui_feed_is_at_bottom(void) {
    Clay_ScrollContainerData data = Clay_GetScrollContainerData(chat_feed_id());
    if (!data.found || data.scrollPosition == NULL) {
        return true;
    }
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
    const FeedLastLayout *last = chat_feed_last_layout();
    if (last->heights == NULL || last->count != state->window.count || last->end <= last->first) {
        return info;
    }
    size_t n = last->end - last->first;
    float *measured = arena_alloc_array(frame, n, sizeof(float), alignof(float));
    if (measured == NULL) {
        return info;
    }
    for (size_t i = 0; i < n; i++) {
        uint32_t row = (uint32_t)(last->first + i);
        Clay_ElementData data = Clay_GetElementData(Clay_GetElementIdWithIndex(CLAY_STRING(CHAT_FEED_ROW_ID), row));
        measured[i] = data.found ? data.boundingBox.height : last->heights[row];
    }
    info.first = last->first;
    info.end = last->end;
    info.measured = measured;
    info.width = chat_feed_width();
    info.was_at_bottom = ui_feed_is_at_bottom();
    info.anchor = ui_feed_capture_anchor(state, frame);
    return info;
}

static Clay_BoundingBox chat_feed_row_box(const char *id, size_t row, bool *out_found) {
    Clay_ElementData data = Clay_GetElementData(Clay_GetElementIdWithIndex(clay_str(str_from_cstr(id)),
                                                                           (uint32_t)row));
    *out_found = data.found;
    return data.boundingBox;
}

static size_t chat_feed_row_at(const FeedLastLayout *last, float y) {
    for (size_t row = last->first; row < last->end; row++) {
        bool found = false;
        Clay_BoundingBox box = chat_feed_row_box(CHAT_FEED_ROW_ID, row, &found);
        if (found && y < box.y + box.height) {
            return row;
        }
    }
    return last->end - 1u;
}

static bool chat_feed_contains(float x, float y) {
    Clay_ElementId id = chat_feed_id();
    Clay_ElementData feed = Clay_GetElementData(id);
    Clay_BoundingBox box = feed.boundingBox;
    return feed.found && Clay_PointerOver(id) &&
           x >= box.x && x < box.x + box.width && y >= box.y && y < box.y + box.height;
}

static bool chat_feed_has_rows(const AppState *state, const FeedLastLayout *last) {
    return last->end > last->first && last->end <= state->window.count;
}

static const RichLayout *chat_feed_body_layout(const AppState *state, StrSlice body, Arena *frame) {
    return rich_view_layout(state, body, chat_feed_text_width(chat_feed_width()), true, frame);
}

FeedTextHit ui_feed_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame) {
    FeedTextHit hit = {0};
    const FeedLastLayout *last = chat_feed_last_layout();
    if ((!should_clamp && !chat_feed_contains(x, y)) || !chat_feed_has_rows(state, last)) {
        return hit;
    }
    size_t row = chat_feed_row_at(last, y);
    const ChatMessage *msg = &state->window.items[row];
    hit.found = true;
    hit.message_id = msg->id;
    bool has_body = false;
    Clay_BoundingBox body = chat_feed_row_box(CHAT_FEED_BODY_ID, row, &has_body);
    if (!has_body || y < body.y) {
        return hit;
    }
    StrSlice msg_body = mw_msg_body(&state->window, msg);
    if (y >= body.y + body.height) {
        hit.offset = (uint32_t)msg_body.len;
        return hit;
    }
    const RichLayout *layout = chat_feed_body_layout(state, msg_body, frame);
    if (layout != NULL) {
        RichStyle style = rich_view_style(state, true);
        hit.offset = (uint32_t)rich_text_offset_at(layout, msg_body, x - body.x, y - body.y, &style);
    }
    return hit;
}

bool ui_feed_pointer_over_text(void) {
    Clay_ElementIdArray ids = Clay_GetPointerOverIds();
    uint32_t body_id = Clay_GetElementId(CLAY_STRING(CHAT_FEED_BODY_ID)).baseId;
    for (int32_t i = 0; i < ids.length; i++) {
        if (ids.internalArray[i].baseId == body_id) {
            return true;
        }
    }
    return false;
}

bool ui_feed_bounds(float *out_top, float *out_bottom) {
    Clay_ElementData feed = Clay_GetElementData(chat_feed_id());
    if (!feed.found) {
        return false;
    }
    *out_top = feed.boundingBox.y;
    *out_bottom = feed.boundingBox.y + feed.boundingBox.height;
    return true;
}

static bool chat_feed_rich_target(const RichLayout *layout, StrSlice body, float x, float y, StrSlice *out_link,
                                  StrSlice *out_code_copy) {
    const RichBlock *code = rich_text_code_copy_at(layout, x, y);
    if (code != NULL && (size_t)code->code_start + code->code_len <= body.len) {
        if (out_code_copy != NULL) {
            *out_code_copy = str_make(&body.ptr[code->code_start], code->code_len);
        }
        return true;
    }
    const RichRun *link = rich_text_link_at(layout, x, y);
    if (link == NULL) {
        return false;
    }
    if (out_link != NULL) {
        *out_link = link->link_url;
    }
    return true;
}

static bool chat_feed_card_click(const AppState *state, size_t row, float x, float y, Arena *frame, StrSlice *out_link,
                                 StrSlice *out_code_copy) {
    bool has_text = false;
    Clay_BoundingBox box = chat_feed_row_box(FEED_CARD_TEXT_ID, row, &has_text);
    if (!has_text || x < box.x || x >= box.x + box.width || y < box.y || y >= box.y + box.height) {
        return false;
    }
    Card *card = arena_alloc(frame, sizeof(*card), _Alignof(Card));
    if (card == NULL || !app_apps_card_for_row(state, (uint32_t)row, card)) {
        return false;
    }
    StrSlice text = str_from_cstr(card->text);
    float text_w = chat_feed_card_width(chat_feed_width()) - FEED_CARD_PAD_X;
    const RichLayout *layout = rich_view_layout(state, text, text_w, true, frame);
    return layout != NULL && chat_feed_rich_target(layout, text, x - box.x, y - box.y, out_link, out_code_copy);
}

bool ui_feed_rich_click(const AppState *state, float x, float y, Arena *frame, StrSlice *out_link,
                        StrSlice *out_code_copy) {
    if (out_link != NULL) {
        *out_link = (StrSlice){0};
    }
    if (out_code_copy != NULL) {
        *out_code_copy = (StrSlice){0};
    }
    const FeedLastLayout *last = chat_feed_last_layout();
    if (!chat_feed_contains(x, y) || !chat_feed_has_rows(state, last)) {
        return false;
    }
    size_t row = chat_feed_row_at(last, y);
    const ChatMessage *msg = &state->window.items[row];
    if (msg->is_deleted) {
        return false;
    }
    if (mw_msg_card(&state->window, msg).len > 0 &&
        chat_feed_card_click(state, row, x, y, frame, out_link, out_code_copy)) {
        return true;
    }
    bool has_body = false;
    Clay_BoundingBox body = chat_feed_row_box(CHAT_FEED_BODY_ID, row, &has_body);
    if (!has_body || x < body.x || x >= body.x + body.width || y < body.y || y >= body.y + body.height) {
        return false;
    }
    StrSlice msg_body = mw_msg_body(&state->window, msg);
    if (msg_body.len == 0) {
        return false;
    }
    const RichLayout *layout = chat_feed_body_layout(state, msg_body, frame);
    if (layout == NULL) {
        return false;
    }
    return chat_feed_rich_target(layout, msg_body, x - body.x, y - body.y, out_link, out_code_copy);
}
