#ifndef CLACK_UI_RICH_VIEW_H
#define CLACK_UI_RICH_VIEW_H

#include <stdbool.h>
#include <stdint.h>

#include "clay.h"
#include "core/arena.h"
#include "core/str.h"
#include "ui/app.h"
#include "ui/rich_text.h"
#include "ui/text.h"

// Glue between rich_text (pure layout), Clay and the renderer (Part 4).
//
// Clay cannot place color emoji or custom emotes inside its own text
// elements, so message bodies, the composer line, reaction chips and picker
// cells are laid out here and emitted as fixed-size Clay "custom" elements
// (UiCustom, render.h) that the renderer draws run by run.

// Inline emoji/emote side relative to the body line height, and the side of
// emoji in "jumbo" (emoji-only) messages, in points.
#define RICH_VIEW_JUMBO_PT 34.0f

// The fonts used for measuring. Set once per frame by ui_build_layout.
void rich_view_begin_frame(UiText *text);

// Style for message bodies (`:shortcode:` resolved, jumbo allowed) or for
// the composer (typed text shown as is, emoji in color).
RichStyle rich_view_style(const AppState *state, bool is_message);

// Lays out `text` (NULL on failure: callers fall back to plain Clay text).
const RichLayout *rich_view_layout(const AppState *state, StrSlice text, float max_width, bool is_message,
                                   Arena *frame);

// Emits a message body wrapped at max_width (points) as element `id`, with
// source bytes [sel_start, sel_end) highlighted (equal: no selection).
void rich_view_body(const AppState *state, Clay_ElementId id, StrSlice text, float max_width, Clay_Color color,
                    size_t sel_start, size_t sel_end, Arena *frame);

// Single-line UI label (user name, channel name, status) that automatically
// uses the color emoji atlas path when `text` contains emoji clusters, and
// falls back to fast plain CLAY_TEXT for ASCII/non-emoji strings (Part 11).
void rich_view_inline(const AppState *state, StrSlice text, uint16_t font_id, Clay_Color color,
                      Arena *frame);

// One emoji or custom emote in a side x side box. `name` is a shortcode
// or emote name; unknown names draw as text.
void rich_view_glyph(const AppState *state, StrSlice name, float side, Arena *frame);
// The same for a standard emoji by table index or a custom emote by index.
void rich_view_glyph_item(const AppState *state, bool is_custom, uint32_t index, float side, Arena *frame);

#endif
