#ifndef CLACK_UI_UNREAD_H
#define CLACK_UI_UNREAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ui/model/tables/message_window.h"

#define UNREAD_NO_DIVIDER SIZE_MAX

size_t unread_divider_index(const MessageWindow *window, uint64_t watermark, uint64_t self_user_id);

uint64_t unread_cursor_for_mark_unread(uint64_t message_id);

size_t unread_next_channel(const uint32_t *unread_counts, size_t count, size_t current, bool is_forward);

bool unread_divider_is_above(size_t divider_index, size_t first_visible);

#endif
