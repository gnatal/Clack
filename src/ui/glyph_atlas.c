#include "ui/glyph_atlas.h"

#include <SDL3_ttf/SDL_ttf.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "ui/atlas_cache.h"

#define GLYPH_CELL_PX     64
#define GLYPH_PAD_PX      1   // Transparent border: no bleeding with linear filtering.
#define GLYPH_PAGE_PX     2048
#define GLYPH_PAGE_CELLS  ((GLYPH_PAGE_PX / GLYPH_CELL_PX) * (GLYPH_PAGE_PX / GLYPH_CELL_PX))
#define GLYPH_PAGES       2
// Point size the emoji font is opened at. Apple's font has a 64 px strike;
// other color fonts are scaled by FreeType to about this height.
#define GLYPH_RASTER_PT   64.0f
#define GLYPH_RASTER_BUDGET 24
// Quads queued before the batch is drawn anyway (bounds the buffers).
#define GLYPH_BATCH_QUADS 4096

static const char *const EMOJI_FONT_CANDIDATES[] = {
    "/System/Library/Fonts/Apple Color Emoji.ttc",
    "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/google-noto-emoji/NotoColorEmoji.ttf",
    "C:/Windows/Fonts/seguiemj.ttf",
};

// One queued picture. The batch is a single pool, sorted by texture when
// drawn: any number of distinct textures (atlas pages, one strip per custom
// emote) costs one draw call each per flush. Quads never overlap one
// another (they are separate glyphs), so reordering them across textures
// cannot change the picture.
typedef struct {
    SDL_Texture *texture;
    uint32_t seq;  // Queue order: kept within one texture.
    SDL_Vertex verts[4];
} GlyphQuad;

struct GlyphAtlas {
    SDL_Renderer *renderer;
    TTF_Font *font;  // NULL: no color emoji font on this system.
    SDL_Texture *pages[GLYPH_PAGES];
    AtlasCache *cache;
    bool *is_blank;  // Per cell: the font has no glyph (draw a placeholder).
    int raster_left;
    GlyphQuad *quads;          // GLYPH_BATCH_QUADS, heap.
    uint32_t quad_count;
    SDL_Vertex *draw_verts;    // Scratch for one texture's run of quads.
    int *draw_indices;         // Fixed 0,1,2,0,2,3 pattern for every quad.
    GlyphAtlasStats stats;
};

static const char *glyph_pick_font(void) {
    for (size_t i = 0; i < SDL_arraysize(EMOJI_FONT_CANDIDATES); i++) {
        SDL_PathInfo info;
        if (SDL_GetPathInfo(EMOJI_FONT_CANDIDATES[i], &info) && info.type == SDL_PATHTYPE_FILE) {
            return EMOJI_FONT_CANDIDATES[i];
        }
    }
    return NULL;
}

ErrCode glyph_atlas_create(SDL_Renderer *renderer, GlyphAtlas **out_atlas) {
    if (renderer == NULL || out_atlas == NULL) {
        return ERR_INVALID_ARG;
    }
    GlyphAtlas *atlas = calloc(1, sizeof(*atlas));
    if (atlas == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    atlas->renderer = renderer;
    atlas->quads = calloc(GLYPH_BATCH_QUADS, sizeof(GlyphQuad));
    atlas->draw_verts = calloc((size_t)GLYPH_BATCH_QUADS * 4u, sizeof(SDL_Vertex));
    atlas->draw_indices = calloc((size_t)GLYPH_BATCH_QUADS * 6u, sizeof(int));
    atlas->is_blank = calloc((size_t)GLYPH_PAGES * GLYPH_PAGE_CELLS, sizeof(bool));
    bool has_memory = atlas->quads != NULL && atlas->draw_verts != NULL && atlas->draw_indices != NULL &&
                      atlas->is_blank != NULL;
    ErrCode err = has_memory ? ERR_OK : ERR_OUT_OF_MEMORY;
    for (int q = 0; has_memory && q < GLYPH_BATCH_QUADS; q++) {
        const int pattern[6] = {0, 1, 2, 0, 2, 3};
        for (int i = 0; i < 6; i++) {
            atlas->draw_indices[q * 6 + i] = q * 4 + pattern[i];
        }
    }
    if (err == ERR_OK) {
        err = atlas_cache_create(GLYPH_PAGES * GLYPH_PAGE_CELLS, &atlas->cache);
    }
    if (err != ERR_OK) {
        glyph_atlas_destroy(&atlas);
        return err;
    }
    const char *path = glyph_pick_font();
    atlas->font = (path != NULL) ? TTF_OpenFont(path, GLYPH_RASTER_PT) : NULL;
    if (atlas->font == NULL) {
        LOG_WARN("no color emoji font found: emoji are drawn as text");
    } else {
        LOG_INFO("emoji font %s", path);
    }
    *out_atlas = atlas;
    return ERR_OK;
}

void glyph_atlas_destroy(GlyphAtlas **atlas) {
    if (atlas == NULL || *atlas == NULL) {
        return;
    }
    GlyphAtlas *a = *atlas;
    for (int i = 0; i < GLYPH_PAGES; i++) {
        SDL_DestroyTexture(a->pages[i]);
        a->pages[i] = NULL;
    }
    if (a->font != NULL) {
        TTF_CloseFont(a->font);
        a->font = NULL;
    }
    atlas_cache_destroy(&a->cache);
    free(a->quads);
    a->quads = NULL;
    free(a->draw_verts);
    a->draw_verts = NULL;
    free(a->draw_indices);
    a->draw_indices = NULL;
    free(a->is_blank);
    a->is_blank = NULL;
    free(a);
    *atlas = NULL;
}

bool glyph_atlas_has_font(const GlyphAtlas *atlas) {
    return atlas != NULL && atlas->font != NULL;
}

void glyph_atlas_begin_frame(GlyphAtlas *atlas) {
    atlas->raster_left = GLYPH_RASTER_BUDGET;
    atlas_cache_begin_frame(atlas->cache);
}

GlyphAtlasStats glyph_atlas_stats(const GlyphAtlas *atlas) {
    GlyphAtlasStats stats = atlas->stats;
    stats.cells_used = atlas_cache_stats(atlas->cache).used;
    return stats;
}

// ===========================================================================
// Rasterizing
// ===========================================================================

static SDL_Rect glyph_cell_rect(uint32_t cell) {
    uint32_t in_page = cell % GLYPH_PAGE_CELLS;
    uint32_t per_row = GLYPH_PAGE_PX / GLYPH_CELL_PX;
    SDL_Rect r = {(int)(in_page % per_row) * GLYPH_CELL_PX, (int)(in_page / per_row) * GLYPH_CELL_PX,
                  GLYPH_CELL_PX, GLYPH_CELL_PX};
    return r;
}

static SDL_Texture *glyph_page(GlyphAtlas *atlas, uint32_t cell) {
    uint32_t page = cell / GLYPH_PAGE_CELLS;
    if (atlas->pages[page] == NULL) {
        SDL_Texture *tex = SDL_CreateTexture(atlas->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                             GLYPH_PAGE_PX, GLYPH_PAGE_PX);
        if (tex == NULL) {
            return NULL;
        }
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        atlas->pages[page] = tex;
    }
    return atlas->pages[page];
}

// Bounding box of the non-transparent pixels (the font's surface includes
// line spacing and side bearings, which would shrink the emoji).
static SDL_Rect glyph_alpha_bounds(SDL_Surface *s) {
    int min_x = s->w;
    int min_y = s->h;
    int max_x = -1;
    int max_y = -1;
    for (int y = 0; y < s->h; y++) {
        const Uint8 *row = (const Uint8 *)s->pixels + (size_t)y * (size_t)s->pitch;
        for (int x = 0; x < s->w; x++) {
            if (row[x * 4 + 3] > 8) {
                min_x = SDL_min(min_x, x);
                max_x = SDL_max(max_x, x);
                min_y = SDL_min(min_y, y);
                max_y = SDL_max(max_y, y);
            }
        }
    }
    SDL_Rect r = {0, 0, 0, 0};
    if (max_x >= min_x && max_y >= min_y) {
        r = (SDL_Rect){min_x, min_y, max_x - min_x + 1, max_y - min_y + 1};
    }
    return r;
}

// Renders the cluster and scales it into a cleared cell-sized surface.
static SDL_Surface *glyph_render_cell(GlyphAtlas *atlas, StrSlice cluster) {
    SDL_Color white = {255, 255, 255, 255};
    SDL_Surface *raw = TTF_RenderText_Blended(atlas->font, cluster.ptr, cluster.len, white);
    SDL_Surface *rgba = (raw != NULL) ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : NULL;
    SDL_DestroySurface(raw);
    SDL_Surface *cell = SDL_CreateSurface(GLYPH_CELL_PX, GLYPH_CELL_PX, SDL_PIXELFORMAT_RGBA32);
    if (rgba == NULL || cell == NULL) {
        SDL_DestroySurface(rgba);
        SDL_DestroySurface(cell);
        return NULL;
    }
    SDL_FillSurfaceRect(cell, NULL, 0);
    SDL_Rect src = glyph_alpha_bounds(rgba);
    if (src.w > 0) {
        float inner = (float)(GLYPH_CELL_PX - 2 * GLYPH_PAD_PX);
        float scale = SDL_min(inner / (float)src.w, inner / (float)src.h);
        int w = SDL_max(1, (int)((float)src.w * scale));
        int h = SDL_max(1, (int)((float)src.h * scale));
        SDL_Rect dst = {(GLYPH_CELL_PX - w) / 2, (GLYPH_CELL_PX - h) / 2, w, h};
        SDL_SetSurfaceBlendMode(rgba, SDL_BLENDMODE_NONE);
        SDL_BlitSurfaceScaled(rgba, &src, cell, &dst, SDL_SCALEMODE_LINEAR);
    }
    SDL_DestroySurface(rgba);
    return cell;
}

// Draws `cluster` into a free cell. Returns false when out of budget/space.
static bool glyph_rasterize(GlyphAtlas *atlas, StrSlice cluster, uint32_t *out_cell, bool *out_needs_frame) {
    if (atlas->raster_left <= 0) {
        *out_needs_frame = true;
        return false;
    }
    uint32_t cell = 0;
    bool was_evicted = false;
    if (atlas_cache_insert(atlas->cache, cluster, &cell, &was_evicted) != ERR_OK) {
        return false;
    }
    atlas->raster_left--;
    atlas->stats.rasterized++;
    SDL_Surface *surface = glyph_render_cell(atlas, cluster);
    SDL_Texture *page = glyph_page(atlas, cell);
    SDL_Rect r = glyph_cell_rect(cell);
    bool is_ok = surface != NULL && page != NULL && SDL_UpdateTexture(page, &r, surface->pixels, surface->pitch);
    atlas->is_blank[cell] = !is_ok;
    SDL_DestroySurface(surface);
    *out_cell = cell;
    return true;
}

// ===========================================================================
// Batching
// ===========================================================================

void glyph_atlas_queue_texture(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src, SDL_FRect dst) {
    float tw = 0.0f;
    float th = 0.0f;
    if (texture == NULL || !SDL_GetTextureSize(texture, &tw, &th) || tw <= 0.0f || th <= 0.0f) {
        return;
    }
    if (atlas->quad_count == GLYPH_BATCH_QUADS) {
        glyph_atlas_flush(atlas);
    }
    float u0 = src.x / tw;
    float v0 = src.y / th;
    float u1 = (src.x + src.w) / tw;
    float v1 = (src.y + src.h) / th;
    SDL_FColor white = {1.0f, 1.0f, 1.0f, 1.0f};
    GlyphQuad *q = &atlas->quads[atlas->quad_count];
    q->texture = texture;
    q->seq = atlas->quad_count;
    q->verts[0] = (SDL_Vertex){{dst.x, dst.y}, white, {u0, v0}};
    q->verts[1] = (SDL_Vertex){{dst.x + dst.w, dst.y}, white, {u1, v0}};
    q->verts[2] = (SDL_Vertex){{dst.x + dst.w, dst.y + dst.h}, white, {u1, v1}};
    q->verts[3] = (SDL_Vertex){{dst.x, dst.y + dst.h}, white, {u0, v1}};
    atlas->quad_count++;
    atlas->stats.quads++;
}

bool glyph_atlas_queue_emoji(GlyphAtlas *atlas, StrSlice cluster, SDL_FRect dst, bool *out_needs_frame) {
    if (atlas == NULL || atlas->font == NULL || cluster.len == 0) {
        return false;
    }
    uint32_t cell = 0;
    if (!atlas_cache_lookup(atlas->cache, cluster, &cell) &&
        !glyph_rasterize(atlas, cluster, &cell, out_needs_frame)) {
        return false;
    }
    if (atlas->is_blank[cell]) {
        return false;  // The font has no picture for it.
    }
    SDL_Rect r = glyph_cell_rect(cell);
    SDL_FRect src = {(float)r.x, (float)r.y, (float)r.w, (float)r.h};
    glyph_atlas_queue_texture(atlas, glyph_page(atlas, cell), src, dst);
    return true;
}

static int glyph_quad_compare(const void *a, const void *b) {
    const GlyphQuad *qa = a;
    const GlyphQuad *qb = b;
    uintptr_t ta = (uintptr_t)qa->texture;
    uintptr_t tb = (uintptr_t)qb->texture;
    if (ta != tb) {
        return (ta < tb) ? -1 : 1;
    }
    return (qa->seq < qb->seq) ? -1 : (qa->seq > qb->seq);
}

void glyph_atlas_flush(GlyphAtlas *atlas) {
    if (atlas == NULL || atlas->quad_count == 0) {
        return;
    }
    qsort(atlas->quads, atlas->quad_count, sizeof(GlyphQuad), glyph_quad_compare);
    uint32_t start = 0;
    while (start < atlas->quad_count) {
        SDL_Texture *texture = atlas->quads[start].texture;
        uint32_t end = start;
        while (end < atlas->quad_count && atlas->quads[end].texture == texture) {
            memcpy(&atlas->draw_verts[(end - start) * 4u], atlas->quads[end].verts, sizeof(SDL_Vertex) * 4u);
            end++;
        }
        int n = (int)(end - start);
        SDL_RenderGeometry(atlas->renderer, texture, atlas->draw_verts, n * 4, atlas->draw_indices, n * 6);
        atlas->stats.draw_calls++;
        start = end;
    }
    atlas->quad_count = 0;
}
