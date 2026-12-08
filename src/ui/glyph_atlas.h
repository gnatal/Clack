#ifndef CLACK_UI_GLYPH_ATLAS_H
#define CLACK_UI_GLYPH_ATLAS_H

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Unified GPU glyph, emoji, and emote atlas with SDL_RenderGeometry batching
// (Parts 4 & 7).
//
// Layout on Page 0 (2048 x 2048 RGBA32):
//   * Top region (y = 0..767): shelf-packed pre-rasterized white ASCII text
//     glyphs for all UI fonts, tinted per-vertex with SDL_FColor at draw time.
//   * Bottom region (y = 768..2047): 640 fixed 64 x 64 cells for color emoji
//     (Page 1 adds 1024 overflow cells lazily if ever needed).
//
// Because text glyphs and color emoji share Page 0, visible chat message rows
// (headers, timestamps, bodies, and inline emoji) accumulate into a single
// vertex buffer and flush in minimal SDL_RenderGeometry draw calls.

#define GLYPH_MAX_FONTS 8u

typedef struct GlyphAtlas GlyphAtlas;

// Never fails for a missing emoji font: glyph_atlas_has_font() is then false
// and callers draw emoji as plain text.
ErrCode glyph_atlas_create(SDL_Renderer *renderer, GlyphAtlas **out_atlas);
void glyph_atlas_destroy(GlyphAtlas **atlas);
bool glyph_atlas_has_font(const GlyphAtlas *atlas);

// Starts a frame: resets the emoji raster budget and LRU stamps.
void glyph_atlas_begin_frame(GlyphAtlas *atlas);

// Drops baked font glyphs (call on pixel-density change so fonts re-bake at
// the new native resolution).
void glyph_atlas_clear_fonts(GlyphAtlas *atlas);

// Queues an ASCII text string using the pre-rasterized font shelf on Page 0.
// Lazily bakes the font's 95 printable ASCII glyphs on first use.
// Returns false if `text` contains non-ASCII bytes or baking failed (caller
// should flush and fall back to TTF_DrawRendererText).
bool glyph_atlas_queue_ascii_text(GlyphAtlas *atlas, uint16_t font_id, TTF_Font *font,
                                  StrSlice text, SDL_FColor color, float x, float y);

// Queues an emoji cluster into `dst` (physical pixels). Returns false when it
// cannot be drawn this frame (no font, budget spent, atlas full); the caller
// then draws a placeholder. Sets *out_needs_frame when it was deferred by
// the budget (another frame should be drawn soon).
bool glyph_atlas_queue_emoji(GlyphAtlas *atlas, StrSlice cluster, SDL_FRect dst, bool *out_needs_frame);

// Queues part of any texture (custom emote frames) with an optional tint color.
void glyph_atlas_queue_texture_tinted(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src,
                                      SDL_FRect dst, SDL_FColor color);
void glyph_atlas_queue_texture(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src, SDL_FRect dst);

// Draws everything queued via SDL_RenderGeometry (grouped by texture).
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
