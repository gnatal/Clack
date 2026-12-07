#ifndef CLACK_UI_GLYPH_ATLAS_H
#define CLACK_UI_GLYPH_ATLAS_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "core/err.h"
#include "core/str.h"

// Color emoji and custom emote drawing (Part 4).
//
// Emoji: every cluster is rasterized once with the system color-emoji font
// into a fixed 64 px cell of a 2048 x 2048 atlas texture (bookkeeping in the
// pure AtlasCache). Rasterizing is capped per frame so a burst of new emoji
// spreads over a few frames instead of stalling one.
//
// Drawing is batched: quads are queued per texture and sent with one
// SDL_RenderGeometry call per texture when the batch is flushed. The
// renderer flushes before anything that could cover a glyph (rectangles,
// images, clip changes), so batching never changes what is on top.
//
// Why not SDL_ttf's own font fallback: color emoji fonts are bitmap fonts
// with fixed strike sizes, so emoji mixed into a text run come out at the
// wrong size and baseline; and shaping long mixed runs per frame is slow.

typedef struct GlyphAtlas GlyphAtlas;

// Never fails for a missing emoji font: glyph_atlas_has_font() is then false
// and callers draw emoji as plain text.
ErrCode glyph_atlas_create(SDL_Renderer *renderer, GlyphAtlas **out_atlas);
void glyph_atlas_destroy(GlyphAtlas **atlas);
bool glyph_atlas_has_font(const GlyphAtlas *atlas);

// Starts a frame: resets the raster budget and LRU stamps.
void glyph_atlas_begin_frame(GlyphAtlas *atlas);

// Queues an emoji cluster into `dst` (physical pixels). Returns false when it
// cannot be drawn this frame (no font, budget spent, atlas full); the caller
// then draws a placeholder. Sets *out_needs_frame when it was deferred by
// the budget (another frame should be drawn soon).
bool glyph_atlas_queue_emoji(GlyphAtlas *atlas, StrSlice cluster, SDL_FRect dst, bool *out_needs_frame);
// Queues part of any texture (custom emote frames).
void glyph_atlas_queue_texture(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src, SDL_FRect dst);
// Draws everything queued.
void glyph_atlas_flush(GlyphAtlas *atlas);

typedef struct {
    uint64_t rasterized;
    uint64_t draw_calls;
    uint64_t quads;
    uint32_t cells_used;
} GlyphAtlasStats;

GlyphAtlasStats glyph_atlas_stats(const GlyphAtlas *atlas);

#endif
