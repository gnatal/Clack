#include "ui/unread.h"

size_t unread_divider_index(const MessageWindow *window, uint64_t watermark, uint64_t self_user_id) {
    if (window == NULL || window->count == 0) {
        return UNREAD_NO_DIVIDER;
    }
    uint64_t first_id = mw_first_id(window);
    // The first unread message was not loaded: a divider here would lie.
    if (window->has_older && first_id != 0 && watermark + 1u < first_id) {
        return UNREAD_NO_DIVIDER;
    }
    for (size_t i = 0; i < window->count; i++) {
        const ChatMessage *msg = &window->items[i];
        if (mw_id_is_pending(msg->id) || msg->id <= watermark) {
            continue;
        }
        if (msg->author_id != self_user_id) {
            return i;
        }
    }
    return UNREAD_NO_DIVIDER;
}

uint64_t unread_cursor_for_mark_unread(uint64_t message_id) {
    return (message_id == 0) ? 0u : message_id - 1u;
}

size_t unread_next_channel(const uint32_t *unread_counts, size_t count, size_t current, bool is_forward) {
    if (unread_counts == NULL || count == 0) {
        return SIZE_MAX;
    }
    // Start just past the open channel; with none open, at the near end.
    size_t start = (current < count) ? current : (is_forward ? count - 1u : 0u);
    for (size_t step = 1; step <= count; step++) {
        size_t i = is_forward ? (start + step) % count : (start + count - (step % count)) % count;
        if (i != current && unread_counts[i] > 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

bool unread_divider_is_above(size_t divider_index, size_t first_visible) {
    return divider_index != UNREAD_NO_DIVIDER && divider_index < first_visible;
}
