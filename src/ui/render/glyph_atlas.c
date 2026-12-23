#include "ui/render/glyph_atlas.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "ui/model/layout/atlas_cache.h"

#define GLYPH_CELL_PX        64
#define GLYPH_PAD_PX         1
#define GLYPH_PAGE_PX        1024
#define GLYPH_TEXT_PAGE_PX   512
#define GLYPH_COLS_PER_PAGE  (GLYPH_PAGE_PX / GLYPH_CELL_PX)
#define GLYPH_PAGE_CELLS     (GLYPH_COLS_PER_PAGE * (GLYPH_PAGE_PX / GLYPH_CELL_PX))
#define GLYPH_PAGES          2
#define GLYPH_TOTAL_CELLS    (GLYPH_PAGE_CELLS * GLYPH_PAGES)

#define GLYPH_ASCII_FIRST    32u
#define GLYPH_ASCII_LAST     126u
#define GLYPH_ASCII_COUNT    (GLYPH_ASCII_LAST - GLYPH_ASCII_FIRST + 1u)

#define GLYPH_RASTER_PT      64.0f
#define GLYPH_RASTER_BUDGET  24
#define GLYPH_BATCH_QUADS    512

static const char *const EMOJI_FONT_CANDIDATES[] = {
    "/System/Library/Fonts/Apple Color Emoji.ttc",
    "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/noto/NotoColorEmoji.ttf",
    "/usr/share/fonts/noto-emoji/NotoColorEmoji.ttf",
    "/usr/share/fonts/google-noto-emoji/NotoColorEmoji.ttf",
    "/usr/share/fonts/google-noto-color-emoji-fonts/NotoColorEmoji.ttf",
    "C:/Windows/Fonts/seguiemj.ttf",
};

typedef enum {
    GLYPH_UNBAKED = 0,
    GLYPH_EMPTY   = 1,
    GLYPH_BAKED   = 2,
} BakedGlyphState;

typedef struct {
    BakedGlyphState state;
    SDL_FRect src;
    float offset_x;
    float offset_y;
    float advance;
} BakedGlyph;

typedef struct {
    bool bake_failed;
    TTF_Font *font;
    BakedGlyph glyphs[GLYPH_ASCII_COUNT];
} BakedFont;

typedef struct {
    SDL_Texture *texture;
    uint32_t seq;
    SDL_Vertex verts[4];
} GlyphQuad;

struct GlyphAtlas {
    SDL_Renderer *renderer;
    const char *emoji_font_path;
    bool emoji_font_tried;
    TTF_Font *font;
    SDL_Texture *text_page;
    SDL_Texture *pages[GLYPH_PAGES];
    AtlasCache *cache;
    bool *is_blank;
    int raster_left;

    int shelf_x;
    int shelf_y;
    int shelf_h;
    BakedFont fonts[GLYPH_MAX_FONTS];
    uint8_t *text_alpha;
    bool has_pending;
    SDL_Rect pending;

    GlyphQuad *quads;
    uint32_t quad_count;
    SDL_Vertex *draw_verts;
    int *draw_indices;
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
    atlas->is_blank = calloc(GLYPH_TOTAL_CELLS, sizeof(bool));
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
        err = atlas_cache_create(GLYPH_TOTAL_CELLS, &atlas->cache);
    }
    if (err != ERR_OK) {
        glyph_atlas_destroy(&atlas);
        return err;
    }
    atlas->emoji_font_path = glyph_pick_font();
    if (atlas->emoji_font_path == NULL) {
        LOG_WARN("no color emoji font found: emoji are drawn as text");
    }
    *out_atlas = atlas;
    return ERR_OK;
}

void glyph_atlas_destroy(GlyphAtlas **atlas) {
    if (atlas == NULL || *atlas == NULL) {
        return;
    }
    GlyphAtlas *a = *atlas;
    SDL_DestroyTexture(a->text_page);
    a->text_page = NULL;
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
    free(a->text_alpha);
    a->text_alpha = NULL;
    free(a);
    *atlas = NULL;
}

static TTF_Font *glyph_ensure_emoji_font(GlyphAtlas *atlas) {
    if (atlas->font != NULL) {
        return atlas->font;
    }
    if (atlas->emoji_font_tried || atlas->emoji_font_path == NULL) {
        return NULL;
    }
    atlas->emoji_font_tried = true;
    atlas->font = TTF_OpenFont(atlas->emoji_font_path, GLYPH_RASTER_PT);
    if (atlas->font != NULL) {
        LOG_INFO("emoji font %s", atlas->emoji_font_path);
    }
    return atlas->font;
}

void glyph_atlas_begin_frame(GlyphAtlas *atlas) {
    atlas->raster_left = GLYPH_RASTER_BUDGET;
    atlas_cache_begin_frame(atlas->cache);
}

void glyph_atlas_clear_fonts(GlyphAtlas *atlas) {
    if (atlas == NULL) {
        return;
    }
    glyph_atlas_flush(atlas);
    memset(atlas->fonts, 0, sizeof(atlas->fonts));
    atlas->shelf_x = 0;
    atlas->shelf_y = 0;
    atlas->shelf_h = 0;
    if (atlas->text_alpha != NULL) {
        memset(atlas->text_alpha, 0, (size_t)GLYPH_TEXT_PAGE_PX * (size_t)GLYPH_TEXT_PAGE_PX);
    }
    atlas->has_pending = false;
}

GlyphAtlasStats glyph_atlas_stats(const GlyphAtlas *atlas) {
    GlyphAtlasStats stats = atlas->stats;
    stats.cells_used = atlas_cache_stats(atlas->cache).used;
    return stats;
}

static SDL_Texture *glyph_ensure_text_page(GlyphAtlas *atlas) {
    if (atlas->text_page == NULL) {
        SDL_Texture *tex = SDL_CreateTexture(atlas->renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                             GLYPH_TEXT_PAGE_PX, GLYPH_TEXT_PAGE_PX);
        if (tex == NULL) {
            return NULL;
        }
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
        atlas->text_page = tex;
    }
    return atlas->text_page;
}

static SDL_Texture *glyph_ensure_page(GlyphAtlas *atlas, uint32_t page) {
    if (page >= GLYPH_PAGES) {
        return NULL;
    }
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

static SDL_Rect glyph_cell_rect(uint32_t cell) {
    uint32_t in_page = cell % GLYPH_PAGE_CELLS;
    uint32_t col = in_page % GLYPH_COLS_PER_PAGE;
    uint32_t row = in_page / GLYPH_COLS_PER_PAGE;
    return (SDL_Rect){(int)col * GLYPH_CELL_PX, (int)row * GLYPH_CELL_PX, GLYPH_CELL_PX, GLYPH_CELL_PX};
}

static SDL_Texture *glyph_cell_page(GlyphAtlas *atlas, uint32_t cell) {
    uint32_t page = cell / GLYPH_PAGE_CELLS;
    return glyph_ensure_page(atlas, page);
}

static SDL_Rect glyph_alpha_bounds(SDL_Surface *s, Uint8 threshold) {
    int min_x = s->w;
    int min_y = s->h;
    int max_x = -1;
    int max_y = -1;
    for (int y = 0; y < s->h; y++) {
        const Uint8 *row = (const Uint8 *)s->pixels + (size_t)y * (size_t)s->pitch;
        for (int x = 0; x < s->w; x++) {
            if (row[x * 4 + 3] > threshold) {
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

static bool glyph_shelf_alloc(GlyphAtlas *atlas, int w, int h, int *out_x, int *out_y) {
    int padded_w = w + 2 * GLYPH_PAD_PX;
    int padded_h = h + 2 * GLYPH_PAD_PX;
    if (atlas->shelf_x + padded_w > GLYPH_TEXT_PAGE_PX) {
        atlas->shelf_y += atlas->shelf_h;
        atlas->shelf_x = 0;
        atlas->shelf_h = 0;
    }
    if (atlas->shelf_y + padded_h > GLYPH_TEXT_PAGE_PX) {
        return false;
    }
    *out_x = atlas->shelf_x + GLYPH_PAD_PX;
    *out_y = atlas->shelf_y + GLYPH_PAD_PX;
    atlas->shelf_x += padded_w;
    if (padded_h > atlas->shelf_h) {
        atlas->shelf_h = padded_h;
    }
    return true;
}

static void glyph_pending_include(GlyphAtlas *atlas, SDL_Rect r) {
    if (!atlas->has_pending) {
        atlas->pending = r;
        atlas->has_pending = true;
        return;
    }
    int x0 = SDL_min(atlas->pending.x, r.x);
    int y0 = SDL_min(atlas->pending.y, r.y);
    int x1 = SDL_max(atlas->pending.x + atlas->pending.w, r.x + r.w);
    int y1 = SDL_max(atlas->pending.y + atlas->pending.h, r.y + r.h);
    atlas->pending = (SDL_Rect){x0, y0, x1 - x0, y1 - y0};
}

static bool glyph_stage_alpha(GlyphAtlas *atlas, const SDL_Surface *rgba, SDL_Rect bounds, int ax, int ay) {
    if (atlas->text_alpha == NULL) {
        atlas->text_alpha = calloc((size_t)GLYPH_TEXT_PAGE_PX * (size_t)GLYPH_TEXT_PAGE_PX, 1u);
        if (atlas->text_alpha == NULL) {
            return false;
        }
    }
    if (ax < GLYPH_PAD_PX || ay < GLYPH_PAD_PX || ax + bounds.w + GLYPH_PAD_PX > GLYPH_TEXT_PAGE_PX ||
        ay + bounds.h + GLYPH_PAD_PX > GLYPH_TEXT_PAGE_PX) {
        return false;
    }
    for (int y = 0; y < bounds.h; y++) {
        const Uint8 *src = (const Uint8 *)rgba->pixels + (size_t)(bounds.y + y) * (size_t)rgba->pitch;
        uint8_t *dst = &atlas->text_alpha[(size_t)(ay + y) * GLYPH_TEXT_PAGE_PX + (size_t)ax];
        for (int x = 0; x < bounds.w; x++) {
            dst[x] = src[(size_t)(bounds.x + x) * 4u + 3u];
        }
    }
    glyph_pending_include(atlas, (SDL_Rect){ax - GLYPH_PAD_PX, ay - GLYPH_PAD_PX, bounds.w + 2 * GLYPH_PAD_PX,
                                            bounds.h + 2 * GLYPH_PAD_PX});
    return true;
}

static void glyph_upload_pending(GlyphAtlas *atlas) {
    if (!atlas->has_pending || atlas->text_alpha == NULL || atlas->text_page == NULL) {
        return;
    }
    atlas->has_pending = false;
    SDL_Rect r = atlas->pending;
    size_t pixels = (size_t)r.w * (size_t)r.h;
    uint8_t *rgba = malloc(pixels * 4u);
    if (rgba == NULL) {
        return;
    }
    for (int y = 0; y < r.h; y++) {
        const uint8_t *src = &atlas->text_alpha[(size_t)(r.y + y) * GLYPH_TEXT_PAGE_PX + (size_t)r.x];
        uint8_t *dst = &rgba[(size_t)y * (size_t)r.w * 4u];
        for (int x = 0; x < r.w; x++) {
            dst[(size_t)x * 4u + 0u] = 255u;
            dst[(size_t)x * 4u + 1u] = 255u;
            dst[(size_t)x * 4u + 2u] = 255u;
            dst[(size_t)x * 4u + 3u] = src[x];
        }
    }
    SDL_UpdateTexture(atlas->text_page, &r, rgba, r.w * 4);
    free(rgba);
}

static bool glyph_bake_one_ascii(GlyphAtlas *atlas, BakedFont *bf, TTF_Font *font, uint32_t cp) {
    SDL_Texture *text_page = glyph_ensure_text_page(atlas);
    if (text_page == NULL) {
        bf->bake_failed = true;
        return false;
    }
    int advance = 0;
    if (!TTF_GetGlyphMetrics(font, cp, NULL, NULL, NULL, NULL, &advance)) {
        bf->bake_failed = true;
        return false;
    }
    BakedGlyph *g = &bf->glyphs[cp - GLYPH_ASCII_FIRST];
    g->advance = (float)advance;
    if (cp == ' ') {
        g->state = GLYPH_EMPTY;
        return true;
    }
    SDL_Color white = {255, 255, 255, 255};
    char ch = (char)cp;
    SDL_Surface *raw = TTF_RenderText_Blended(font, &ch, 1u, white);
    SDL_Surface *rgba = (raw != NULL) ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : NULL;
    SDL_DestroySurface(raw);
    if (rgba == NULL) {
        bf->bake_failed = true;
        return false;
    }
    SDL_Rect bounds = glyph_alpha_bounds(rgba, 0);
    if (bounds.w > 0 && bounds.h > 0) {
        int ax = 0;
        int ay = 0;
        if (!glyph_shelf_alloc(atlas, bounds.w, bounds.h, &ax, &ay)) {
            SDL_DestroySurface(rgba);
            bf->bake_failed = true;
            return false;
        }
        if (!glyph_stage_alpha(atlas, rgba, bounds, ax, ay)) {
            SDL_DestroySurface(rgba);
            bf->bake_failed = true;
            return false;
        }
        g->state = GLYPH_BAKED;
        g->src = (SDL_FRect){(float)ax, (float)ay, (float)bounds.w, (float)bounds.h};
        g->offset_x = (float)bounds.x;
        g->offset_y = (float)bounds.y;
        atlas->stats.text_glyphs_baked++;
    } else {
        g->state = GLYPH_EMPTY;
    }
    SDL_DestroySurface(rgba);
    return true;
}

static bool glyph_str_is_printable_ascii(StrSlice text) {
    for (size_t i = 0; i < text.len; i++) {
        uint8_t c = (uint8_t)text.ptr[i];
        if (c < GLYPH_ASCII_FIRST || c > GLYPH_ASCII_LAST) {
            return false;
        }
    }
    return true;
}

bool glyph_atlas_queue_ascii_text(GlyphAtlas *atlas, uint16_t font_id, TTF_Font *font,
                                  StrSlice text, SDL_FColor color, float x, float y) {
    if (atlas == NULL || font == NULL || font_id >= GLYPH_MAX_FONTS || text.len == 0) {
        return false;
    }
    if (!glyph_str_is_printable_ascii(text)) {
        return false;
    }
    BakedFont *bf = &atlas->fonts[font_id];
    if (bf->bake_failed) {
        return false;
    }
    if (bf->font != font) {
        memset(bf, 0, sizeof(*bf));
        bf->font = font;
    }
    float pen_x = x;
    uint32_t prev_cp = 0;
    for (size_t i = 0; i < text.len; i++) {
        uint32_t cp = (uint8_t)text.ptr[i];
        BakedGlyph *g = &bf->glyphs[cp - GLYPH_ASCII_FIRST];
        if (g->state == GLYPH_UNBAKED && !glyph_bake_one_ascii(atlas, bf, font, cp)) {
            return false;
        }
        if (prev_cp != 0) {
            int kern = 0;
            if (TTF_GetGlyphKerning(font, prev_cp, cp, &kern)) {
                pen_x += (float)kern;
            }
        }
        if (g->state == GLYPH_BAKED) {
            SDL_FRect dst = {pen_x + g->offset_x, y + g->offset_y, g->src.w, g->src.h};
            glyph_atlas_queue_texture_tinted(atlas, atlas->text_page, g->src, dst, color);
        }
        pen_x += g->advance;
        prev_cp = cp;
    }
    return true;
}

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
    SDL_Rect src = glyph_alpha_bounds(rgba, 8);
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
    SDL_Texture *page = glyph_cell_page(atlas, cell);
    SDL_Rect r = glyph_cell_rect(cell);
    bool is_ok = surface != NULL && page != NULL && SDL_UpdateTexture(page, &r, surface->pixels, surface->pitch);
    atlas->is_blank[cell] = !is_ok;
    SDL_DestroySurface(surface);
    *out_cell = cell;
    return true;
}

void glyph_atlas_queue_texture_tinted(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src,
                                      SDL_FRect dst, SDL_FColor color) {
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
    GlyphQuad *q = &atlas->quads[atlas->quad_count];
    q->texture = texture;
    q->seq = atlas->quad_count;
    q->verts[0] = (SDL_Vertex){{dst.x, dst.y}, color, {u0, v0}};
    q->verts[1] = (SDL_Vertex){{dst.x + dst.w, dst.y}, color, {u1, v0}};
    q->verts[2] = (SDL_Vertex){{dst.x + dst.w, dst.y + dst.h}, color, {u1, v1}};
    q->verts[3] = (SDL_Vertex){{dst.x, dst.y + dst.h}, color, {u0, v1}};
    atlas->quad_count++;
    atlas->stats.quads++;
}

void glyph_atlas_queue_texture(GlyphAtlas *atlas, SDL_Texture *texture, SDL_FRect src, SDL_FRect dst) {
    SDL_FColor white = {1.0f, 1.0f, 1.0f, 1.0f};
    glyph_atlas_queue_texture_tinted(atlas, texture, src, dst, white);
}

bool glyph_atlas_queue_emoji(GlyphAtlas *atlas, StrSlice cluster, SDL_FRect dst, bool *out_needs_frame) {
    if (atlas == NULL || cluster.len == 0 || glyph_ensure_emoji_font(atlas) == NULL) {
        return false;
    }
    uint32_t cell = 0;
    if (!atlas_cache_lookup(atlas->cache, cluster, &cell) &&
        !glyph_rasterize(atlas, cluster, &cell, out_needs_frame)) {
        return false;
    }
    if (atlas->is_blank[cell]) {
        return false;
    }
    SDL_Rect r = glyph_cell_rect(cell);
    SDL_FRect src = {(float)r.x, (float)r.y, (float)r.w, (float)r.h};
    glyph_atlas_queue_texture(atlas, glyph_cell_page(atlas, cell), src, dst);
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
    glyph_upload_pending(atlas);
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
