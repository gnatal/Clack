#ifndef CLACK_UI_TEXT_H
#define CLACK_UI_TEXT_H

#include <SDL3/SDL.h>

#include "clay.h"
#include "core/err.h"
#include "core/str.h"
#include "ui/glyph_atlas.h"
#include "ui/text_cache.h"

// Font loading, measurement (for Clay) and drawing via SDL3_ttf.
//
// Fonts are opened at (point size * pixel density) so glyphs are rasterised
// at native resolution; measurements are converted back to logical points.

typedef struct UiText UiText;

// font_path may be NULL to auto-detect a system font.
ErrCode ui_text_create(SDL_Renderer *renderer, const char *font_path, float density,
                       UiText **out_text);
void ui_text_destroy(UiText **text);

// Re-rasterises fonts when the window moves to a display with another scale.
ErrCode ui_text_set_density(UiText *text, float density);
float ui_text_density(const UiText *text);

// Scales logical font sizes (Part 11 zoom, e.g. 0.75..1.50).
ErrCode ui_text_set_zoom(UiText *text, float zoom);
float ui_text_zoom(const UiText *text);

// Clay measure callback; userdata must be the UiText.
Clay_Dimensions ui_text_measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata);

// Width/height of a string in physical pixels.
void ui_text_measure_px(UiText *text, uint16_t font_id, StrSlice str, float *out_w, float *out_h);
// Draws at a physical-pixel position.
void ui_text_draw_px(UiText *text, uint16_t font_id, StrSlice str, Clay_Color color, float x, float y);

// Width of one word in logical points, through a small cache (rich text
// measures every word of every visible message each frame).
float ui_text_width_pt(UiText *text, uint16_t font_id, StrSlice str);
// Line height of a font in logical points.
float ui_text_line_height_pt(UiText *text, uint16_t font_id);
// The color emoji atlas (owned by UiText; lives as long as the renderer).
GlyphAtlas *ui_text_atlas(UiText *text);

// Hit/miss counters for the shaped-text cache (diagnostics).
TextCacheStats ui_text_cache_stats(const UiText *text);

#endif
