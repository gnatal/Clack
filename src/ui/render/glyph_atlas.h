#ifndef CLACK_UI_GLYPH_ATLAS_H
#define CLACK_UI_GLYPH_ATLAS_H

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define GLYPH_MAX_FONTS 10u

typedef struct GlyphAtlas GlyphAtlas;
typedef TTF_Font *(*GlyphFontPrepareFn)(void *userdata, uint16_t font_id);

ErrCode glyph_atlas_create(SDL_Renderer *renderer, GlyphAtlas **out_atlas);
void glyph_atlas_destroy(GlyphAtlas **atlas);

void glyph_atlas_begin_frame(GlyphAtlas *atlas);

void glyph_atlas_clear_fonts(GlyphAtlas *atlas);

bool glyph_atlas_measure_text(GlyphAtlas *atlas, uint16_t font_id, GlyphFontPrepareFn prepare_fn,
                              void *prepare_ctx, StrSlice text, float *out_w);

bool glyph_atlas_queue_text(GlyphAtlas *atlas, uint16_t font_id, GlyphFontPrepareFn prepare_fn,
                            void *prepare_ctx, StrSlice text, SDL_FColor color, float x, float y);

bool glyph_atlas_queue_emoji(GlyphAtlas *atlas, StrSlice cluster, SDL_FRect dst, bool *out_needs_frame);

void glyph_atlas_queue_texture_tinted(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src,
                                      SDL_FRect dst, SDL_FColor color);
void glyph_atlas_queue_texture(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src, SDL_FRect dst);

void glyph_atlas_upload_pending(GlyphAtlas *atlas);
void glyph_atlas_flush(GlyphAtlas *atlas);

typedef struct {
    uint64_t rasterized;
    uint64_t text_glyphs_baked;
    uint64_t draw_calls;
    uint64_t quads;
    uint32_t cells_used;
} GlyphAtlasStats;

GlyphAtlasStats glyph_atlas_stats(const GlyphAtlas *atlas);

#endif
