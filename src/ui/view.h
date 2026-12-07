#ifndef CLACK_UI_VIEW_H
#define CLACK_UI_VIEW_H

#include <stdbool.h>

#include "clay.h"
#include "core/arena.h"
#include "core/str.h"
#include "ui/app.h"
#include "ui/hit.h"
#include "ui/text.h"

// Builds the whole Clay layout for one frame: channel sidebar, chat pane
// (header, virtualized feed, composer), member list and any modal. Reads
// AppState only; every temporary string is allocated from `frame`.
// `text` measures rich text (message bodies with emoji) during layout.
Clay_RenderCommandArray ui_build_layout(const AppState *state, UiText *text, Arena *frame);

// What the pointer is over in the most recent layout (call after
// Clay_SetPointerState with the click position).
UiHit ui_hit_test(float x, float y);

// --- Chat feed scrolling (operate on the most recent layout) ---
bool ui_feed_is_at_bottom(void);
void ui_feed_scroll_to_bottom(void);
// Moves the feed by dy points (positive = towards older messages).
void ui_feed_scroll_by(float dy);
// The first visible message and its offset from the viewport top.
FeedAnchor ui_feed_capture_anchor(const AppState *state, Arena *frame);
// Scrolls so the anchor message is back where it was.
void ui_feed_restore_anchor(const AppState *state, FeedAnchor anchor, Arena *frame);
// Row heights of the last layout, for app_feed_after_layout.
FeedLayoutInfo ui_feed_layout_info(const AppState *state, Arena *frame);

// printf into the frame arena. Returns an empty slice on failure.
__attribute__((format(printf, 2, 3)))
StrSlice ui_frame_format(Arena *frame, const char *fmt, ...);

#endif
