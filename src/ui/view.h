#ifndef CLACK_UI_VIEW_H
#define CLACK_UI_VIEW_H

#include <stdbool.h>

#include "clay.h"
#include "core/arena.h"
#include "core/str.h"
#include "ui/app.h"

// Builds the whole Clay layout for one frame. Reads AppState only; every
// temporary string is allocated from `frame`, which is reset after the frame.
Clay_RenderCommandArray ui_build_layout(const AppState *state, Arena *frame);

// Chat feed scroll helpers (operate on the most recent layout).
bool ui_feed_is_at_bottom(void);
void ui_feed_scroll_to_bottom(void);

// printf into the frame arena. Returns an empty slice on failure.
__attribute__((format(printf, 2, 3)))
StrSlice ui_frame_format(Arena *frame, const char *fmt, ...);

#endif
