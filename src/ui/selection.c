#include "ui/selection.h"

#include <stdlib.h>
#include <string.h>

#include "core/unicode.h"

void selection_clear(FeedSelection *sel) {
    *sel = (FeedSelection){0};
}

void selection_begin(FeedSelection *sel, uint64_t message_id, uint32_t start, uint32_t end) {
    sel->is_active = true;
    sel->is_dragging = true;
    sel->anchor = (TextPos){message_id, start};
    sel->focus = (TextPos){message_id, end};
}

void selection_extend(FeedSelection *sel, TextPos focus) {
    if (sel->is_active) {
        sel->focus = focus;
    }
}

static bool text_pos_less(TextPos a, TextPos b) {
    return a.message_id < b.message_id || (a.message_id == b.message_id && a.offset < b.offset);
}

bool selection_is_empty(const FeedSelection *sel) {
    return !sel->is_active ||
           (sel->anchor.message_id == sel->focus.message_id && sel->anchor.offset == sel->focus.offset);
}

bool selection_range(const FeedSelection *sel, uint64_t id, size_t len, size_t *out_start, size_t *out_end) {
    if (selection_is_empty(sel)) {
        return false;
    }
    bool is_forward = text_pos_less(sel->anchor, sel->focus);
    TextPos first = is_forward ? sel->anchor : sel->focus;
    TextPos last = is_forward ? sel->focus : sel->anchor;
    if (id < first.message_id || id > last.message_id) {
        return false;
    }
    size_t start = (id == first.message_id) ? first.offset : 0u;
    size_t end = (id == last.message_id) ? last.offset : len;
    start = (start > len) ? len : start;
    end = (end > len) ? len : end;
    if (start >= end) {
        return false;
    }
    *out_start = start;
    *out_end = end;
    return true;
}

static bool selection_is_space_at(StrSlice text, size_t pos) {
    char c = text.ptr[pos];
    return c == ' ' || c == '\n' || c == '\t';
}

void selection_word_bounds(StrSlice text, size_t offset, size_t *out_start, size_t *out_end) {
    offset = (offset > text.len) ? text.len : offset;
    if (text.len == 0) {
        *out_start = 0;
        *out_end = 0;
        return;
    }
    size_t probe = (offset == text.len) ? unicode_prev_grapheme(text.ptr, text.len, offset) : offset;
    bool is_space = selection_is_space_at(text, probe);
    size_t start = probe;
    while (start > 0) {
        size_t prev = unicode_prev_grapheme(text.ptr, text.len, start);
        if (selection_is_space_at(text, prev) != is_space) {
            break;
        }
        start = prev;
    }
    size_t end = probe;
    while (end < text.len && selection_is_space_at(text, end) == is_space) {
        end = unicode_next_grapheme(text.ptr, text.len, end);
    }
    *out_start = start;
    *out_end = end;
}

ErrCode selection_copy_text(const FeedSelection *sel, const MessageWindow *window, const RichStyle *style,
                            char **out_text, size_t *out_len) {
    // First pass: size. Bodies are capped and the window holds at most
    // MW_CAPACITY messages, and an emoji is at most a few times longer than
    // its shortcode, so the total cannot overflow size_t.
    size_t total = 0;
    for (size_t i = 0; i < window->count; i++) {
        const ChatMessage *msg = &window->items[i];
        StrSlice body = mw_msg_body(window, msg);
        size_t a = 0;
        size_t b = 0;
        if (selection_range(sel, msg->id, body.len, &a, &b)) {
            total += rich_text_copy_plain(body, a, b, style, NULL, 0) + 1u;  // Plus '\n' or NUL.
        }
    }
    if (total == 0) {
        return ERR_NOT_FOUND;
    }
    char *text = malloc(total);
    if (text == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t used = 0;
    for (size_t i = 0; i < window->count; i++) {
        const ChatMessage *msg = &window->items[i];
        StrSlice body = mw_msg_body(window, msg);
        size_t a = 0;
        size_t b = 0;
        if (!selection_range(sel, msg->id, body.len, &a, &b)) {
            continue;
        }
        if (used > 0) {
            text[used++] = '\n';
        }
        used += rich_text_copy_plain(body, a, b, style, &text[used], total - 1u - used);
    }
    text[used] = '\0';
    *out_text = text;
    *out_len = used;
    return ERR_OK;
}
