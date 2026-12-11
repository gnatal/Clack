#ifndef CLACK_UI_VIEW_H
#define CLACK_UI_VIEW_H

#include <stdbool.h>

#include "clay.h"
#include "core/arena.h"
#include "core/compat.h"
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
// --- Text selection in the feed (most recent layout) ---
typedef struct {
    bool found;
    uint64_t message_id;
    uint32_t offset;  // Byte offset into the displayed body.
} FeedTextHit;
// The message text position under (x, y). should_clamp: points outside the
// feed snap to the nearest drawn row (dragging past an edge).
FeedTextHit ui_feed_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame);
// True when the pointer is over message text (I-beam cursor).
bool ui_feed_pointer_over_text(void);
// Checks if a click in the feed landed on a clickable link or a code block's
// Copy button (Part 12).
bool ui_feed_rich_click(const AppState *state, float x, float y, Arena *frame, StrSlice *out_link,
                        StrSlice *out_code_copy);

// The byte offset in the focused text field (the dialog's when one is open,
// else the composer's) under (x, y). Without should_clamp, false when the
// point is outside the field; with it, x is clamped to the text (dragging).
bool ui_input_text_hit(const AppState *state, float x, float y, bool should_clamp, Arena *frame,
                       size_t *out_offset);
// Top and bottom of the feed viewport, in points.
bool ui_feed_bounds(float *out_top, float *out_bottom);
// Row heights of the last layout, for app_feed_after_layout.
FeedLayoutInfo ui_feed_layout_info(const AppState *state, Arena *frame);

// What to call a conversation: "#general" for a channel, the peer's name for
// direct messages ("Alice (you)" for notes to self). Frame-allocated.
StrSlice ui_channel_title(const AppState *state, const DirChannel *channel, Arena *frame);
// The other person of a direct-message channel (NULL for a #channel or an
// unknown user).
const DirUser *ui_dm_peer(const AppState *state, const DirChannel *channel);

// printf into the frame arena. Returns an empty slice on failure.
CLACK_PRINTF(2, 3)
StrSlice ui_frame_format(Arena *frame, const char *fmt, ...);

#endif
