#ifndef CLACK_UI_UNREAD_H
#define CLACK_UI_UNREAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ui/message_window.h"

// Unread bookkeeping (Part 14A): the "New messages" divider, "Mark unread
// from here" and cycling through unread channels. Pure and SDL-free.

#define UNREAD_NO_DIVIDER SIZE_MAX

// Window row the red "New messages" divider sits above: the first confirmed
// message newer than `watermark` (the last read id when the channel was
// opened) written by someone else. UNREAD_NO_DIVIDER when there is none, or
// when the first unread message lies above the loaded slice (has_older and
// the watermark is older than the first loaded row).
size_t unread_divider_index(const MessageWindow *window, uint64_t watermark, uint64_t self_user_id);

// The read cursor that makes `message_id` the first unread message. Message
// ids are hub-global and strictly increasing, so "everything before it" is
// id - 1. 0 for id 0.
uint64_t unread_cursor_for_mark_unread(uint64_t message_id);

// Next channel (cyclic, skipping `current`) whose unread count is non-zero,
// walking forward or backward. `current` may be SIZE_MAX (no channel open).
// Returns SIZE_MAX when no other channel has unread messages.
size_t unread_next_channel(const uint32_t *unread_counts, size_t count, size_t current, bool is_forward);

// True when the divider row is above the visible rows [first_visible, ...):
// the user has scrolled past it, so the "Jump to first unread" pill shows.
bool unread_divider_is_above(size_t divider_index, size_t first_visible);

#endif
