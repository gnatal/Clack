#ifndef CLACK_UI_RICH_VIEW_H
#define CLACK_UI_RICH_VIEW_H

#include <stdbool.h>
#include <stdint.h>

#include "clay.h"
#include "core/arena.h"
#include "core/str.h"
#include "ui/app/app.h"
#include "ui/model/text/rich_text.h"
#include "ui/render/text.h"

#define RICH_VIEW_JUMBO_PT 34.0f

void rich_view_begin_frame(UiText *text);

RichStyle rich_view_style(const AppState *state, bool is_message);

const RichLayout *rich_view_layout(const AppState *state, StrSlice text, float max_width, bool is_message,
                                   Arena *frame);

void rich_view_body(const AppState *state, Clay_ElementId id, StrSlice text, float max_width, Clay_Color color,
                    size_t sel_start, size_t sel_end, Arena *frame);

void rich_view_wrapped(const AppState *state, StrSlice text, uint16_t font_id, Clay_Color color, float max_width,
                       Arena *frame);

void rich_view_inline(const AppState *state, StrSlice text, uint16_t font_id, Clay_Color color,
                      Arena *frame);

void rich_view_glyph(const AppState *state, StrSlice name, float side, Arena *frame);
void rich_view_glyph_item(const AppState *state, bool is_custom, uint32_t index, float side, Arena *frame);

#endif
