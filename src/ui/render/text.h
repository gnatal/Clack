#ifndef CLACK_UI_TEXT_H
#define CLACK_UI_TEXT_H

#include <SDL3/SDL.h>

#include "clay.h"
#include "core/err.h"
#include "core/str.h"
#include "ui/render/glyph_atlas.h"
#include "ui/model/layout/text_cache.h"

typedef struct UiText UiText;

ErrCode ui_text_create(SDL_Renderer *renderer, const char *font_path, float density,
                       UiText **out_text);
void ui_text_destroy(UiText **text);

ErrCode ui_text_set_density(UiText *text, float density);
float ui_text_density(const UiText *text);

ErrCode ui_text_set_zoom(UiText *text, float zoom);

Clay_Dimensions ui_text_measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata);

void ui_text_measure_px(UiText *text, uint16_t font_id, StrSlice str, float *out_w, float *out_h);
void ui_text_draw_px(UiText *text, uint16_t font_id, StrSlice str, Clay_Color color, float x, float y);

float ui_text_width_pt(UiText *text, uint16_t font_id, StrSlice str);
float ui_text_line_height_pt(UiText *text, uint16_t font_id);
GlyphAtlas *ui_text_atlas(UiText *text);

TextCacheStats ui_text_cache_stats(const UiText *text);

#endif
