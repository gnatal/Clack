#include "ui/render/glyph_atlas.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/str.h"
#include "core/unicode.h"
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
#define GLYPH_EXTRA_SLOTS    512u
#define GLYPH_UPLOAD_STACK   4096u

#define GLYPH_RASTER_PT      64.0f
#define GLYPH_RASTER_BUDGET  24
#define GLYPH_BATCH_QUADS    256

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
    GLYPH_UNSEEN  = 0,
    GLYPH_METRICS = 1,
    GLYPH_EMPTY   = 2,
    GLYPH_BAKED   = 3,
    GLYPH_MISSING = 4,
} BakedGlyphState;

typedef struct {
    uint8_t state;
    SDL_FRect src;
    float offset_x;
    float offset_y;
    float advance;
} BakedGlyph;

typedef struct {
    bool bake_failed;
    BakedGlyph glyphs[GLYPH_ASCII_COUNT];
} BakedFont;

typedef struct {
    uint32_t cp;
    uint16_t font_id;
    BakedGlyph glyph;
} ExtraGlyphSlot;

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
    bool text_page_full;
    uint8_t *text_alpha;
    SDL_Rect pending;
    BakedFont fonts[GLYPH_MAX_FONTS];
    ExtraGlyphSlot *extra;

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
    bool has_memory = atlas->quads != NULL && atlas->draw_verts != NULL && atlas->draw_indices != NULL;
    if (!has_memory) {
        glyph_atlas_destroy(&atlas);
        return ERR_OUT_OF_MEMORY;
    }
    for (int q = 0; q < GLYPH_BATCH_QUADS; q++) {
        const int pattern[6] = {0, 1, 2, 0, 2, 3};
        for (int i = 0; i < 6; i++) {
            atlas->draw_indices[q * 6 + i] = q * 4 + pattern[i];
        }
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
    free(a->extra);
    a->extra = NULL;
    free(a);
    *atlas = NULL;
}

static bool glyph_ensure_emoji_cache(GlyphAtlas *atlas) {
    if (atlas->cache != NULL && atlas->is_blank != NULL) {
        return true;
    }
    if (atlas->is_blank == NULL) {
        atlas->is_blank = calloc(GLYPH_TOTAL_CELLS, sizeof(bool));
    }
    if (atlas->cache == NULL) {
        (void)atlas_cache_create(GLYPH_TOTAL_CELLS, &atlas->cache);
    }
    return atlas->cache != NULL && atlas->is_blank != NULL;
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
    if (atlas->cache != NULL) {
        atlas_cache_begin_frame(atlas->cache);
    }
}

void glyph_atlas_clear_fonts(GlyphAtlas *atlas) {
    if (atlas == NULL) {
        return;
    }
    glyph_atlas_flush(atlas);
    memset(atlas->fonts, 0, sizeof(atlas->fonts));
    if (atlas->extra != NULL) {
        memset(atlas->extra, 0, GLYPH_EXTRA_SLOTS * sizeof(ExtraGlyphSlot));
    }
    atlas->shelf_x = 0;
    atlas->shelf_y = 0;
    atlas->shelf_h = 0;
    atlas->text_page_full = false;
    atlas->pending = (SDL_Rect){0, 0, 0, 0};
    free(atlas->text_alpha);
    atlas->text_alpha = NULL;
}

GlyphAtlasStats glyph_atlas_stats(const GlyphAtlas *atlas) {
    GlyphAtlasStats stats = atlas->stats;
    stats.cells_used = (atlas->cache != NULL) ? atlas_cache_stats(atlas->cache).used : 0u;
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
        atlas->text_page_full = true;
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

static bool glyph_stage_alpha(GlyphAtlas *atlas, const SDL_Surface *rgba, SDL_Rect bounds, int ax, int ay) {
    if (bounds.w <= 0 || bounds.h <= 0 || ax < GLYPH_PAD_PX || ay < GLYPH_PAD_PX ||
        ax + bounds.w + GLYPH_PAD_PX > GLYPH_TEXT_PAGE_PX ||
        ay + bounds.h + GLYPH_PAD_PX > GLYPH_TEXT_PAGE_PX) {
        return false;
    }
    if (atlas->text_alpha == NULL) {
        atlas->text_alpha = calloc((size_t)GLYPH_TEXT_PAGE_PX * (size_t)GLYPH_TEXT_PAGE_PX, 1u);
        if (atlas->text_alpha == NULL) {
            return false;
        }
    }
    for (int y = 0; y < bounds.h; y++) {
        const Uint8 *src = (const Uint8 *)rgba->pixels + (size_t)(bounds.y + y) * (size_t)rgba->pitch;
        uint8_t *dst = &atlas->text_alpha[(size_t)(ay + y) * (size_t)GLYPH_TEXT_PAGE_PX + (size_t)ax];
        for (int x = 0; x < bounds.w; x++) {
            dst[x] = src[(size_t)(bounds.x + x) * 4u + 3u];
        }
    }
    SDL_Rect dirty = {ax - GLYPH_PAD_PX, ay - GLYPH_PAD_PX,
                      bounds.w + 2 * GLYPH_PAD_PX, bounds.h + 2 * GLYPH_PAD_PX};
    if (atlas->pending.w == 0 || atlas->pending.h == 0) {
        atlas->pending = dirty;
    } else {
        int x0 = SDL_min(atlas->pending.x, dirty.x);
        int y0 = SDL_min(atlas->pending.y, dirty.y);
        int x1 = SDL_max(atlas->pending.x + atlas->pending.w, dirty.x + dirty.w);
        int y1 = SDL_max(atlas->pending.y + atlas->pending.h, dirty.y + dirty.h);
        atlas->pending = (SDL_Rect){x0, y0, x1 - x0, y1 - y0};
    }
    return true;
}

void glyph_atlas_upload_pending(GlyphAtlas *atlas) {
    if (atlas == NULL || atlas->pending.w <= 0 || atlas->pending.h <= 0 || atlas->text_alpha == NULL) {
        return;
    }
    SDL_Texture *text_page = glyph_ensure_text_page(atlas);
    if (text_page == NULL) {
        return;
    }
    SDL_Rect r = atlas->pending;
    atlas->pending = (SDL_Rect){0, 0, 0, 0};
    size_t pixels = (size_t)r.w * (size_t)r.h;
    uint8_t stack_buf[GLYPH_UPLOAD_STACK * 4u];
    uint8_t *buf = (pixels <= GLYPH_UPLOAD_STACK) ? stack_buf : malloc(pixels * 4u);
    if (buf == NULL) {
        return;
    }
    for (int y = 0; y < r.h; y++) {
        const uint8_t *src = &atlas->text_alpha[(size_t)(r.y + y) * (size_t)GLYPH_TEXT_PAGE_PX + (size_t)r.x];
        uint8_t *dst = &buf[(size_t)y * (size_t)r.w * 4u];
        for (int x = 0; x < r.w; x++) {
            uint8_t alpha = src[x];
            dst[(size_t)x * 4u + 0u] = (alpha != 0u) ? 255u : 0u;
            dst[(size_t)x * 4u + 1u] = (alpha != 0u) ? 255u : 0u;
            dst[(size_t)x * 4u + 2u] = (alpha != 0u) ? 255u : 0u;
            dst[(size_t)x * 4u + 3u] = alpha;
        }
    }
    (void)SDL_UpdateTexture(text_page, &r, buf, r.w * 4);
    if (buf != stack_buf) {
        free(buf);
    }
}

static bool glyph_cp_is_simple_ltr(uint32_t cp) {
    if (cp >= GLYPH_ASCII_FIRST && cp <= GLYPH_ASCII_LAST) {
        return true;
    }
    if (cp >= 0x00A0u && cp <= 0x024Fu && cp != 0x00ADu) {
        return true;
    }
    if (cp >= 0x0370u && cp <= 0x04FFu) {
        return true;
    }
    if ((cp >= 0x2010u && cp <= 0x2027u) || (cp >= 0x2030u && cp <= 0x205Eu)) {
        return true;
    }
    if (cp >= 0x20A0u && cp <= 0x20CFu) {
        return true;
    }
    return cp >= 0x2190u && cp <= 0x22FFu;
}

static BakedGlyph *glyph_slot_extra(GlyphAtlas *atlas, uint16_t font_id, uint32_t cp, bool create) {
    if (atlas->extra == NULL) {
        if (!create) {
            return NULL;
        }
        atlas->extra = calloc(GLYPH_EXTRA_SLOTS, sizeof(ExtraGlyphSlot));
        if (atlas->extra == NULL) {
            return NULL;
        }
    }
    uint32_t h = (cp * 2654435761u) ^ ((uint32_t)font_id * 40503u);
    uint32_t mask = GLYPH_EXTRA_SLOTS - 1u;
    for (uint32_t probe = 0; probe < 16u; probe++) {
        ExtraGlyphSlot *slot = &atlas->extra[(h + probe) & mask];
        if (slot->cp == cp && slot->font_id == font_id) {
            return &slot->glyph;
        }
        if (slot->cp == 0) {
            if (!create) {
                return NULL;
            }
            slot->cp = cp;
            slot->font_id = font_id;
            memset(&slot->glyph, 0, sizeof(slot->glyph));
            return &slot->glyph;
        }
    }
    return NULL;
}

static BakedGlyph *glyph_slot_for(GlyphAtlas *atlas, uint16_t font_id, uint32_t cp, bool create) {
    if (cp >= GLYPH_ASCII_FIRST && cp <= GLYPH_ASCII_LAST) {
        return &atlas->fonts[font_id].glyphs[cp - GLYPH_ASCII_FIRST];
    }
    return glyph_slot_extra(atlas, font_id, cp, create);
}

static bool glyph_ensure_metrics(GlyphAtlas *atlas, uint16_t font_id, GlyphFontPrepareFn prepare_fn,
                                 void *prepare_ctx, TTF_Font **io_font, uint32_t cp, BakedGlyph *g) {
    if (g->state == GLYPH_MISSING) {
        return false;
    }
    if (g->state != GLYPH_UNSEEN) {
        return true;
    }
    if (*io_font == NULL) {
        *io_font = prepare_fn(prepare_ctx, font_id);
        if (*io_font == NULL) {
            return false;
        }
    }
    if (cp > GLYPH_ASCII_LAST && !TTF_FontHasGlyph(*io_font, cp)) {
        g->state = GLYPH_MISSING;
        return false;
    }
    int advance = 0;
    if (!TTF_GetGlyphMetrics(*io_font, cp, NULL, NULL, NULL, NULL, &advance)) {
        if (cp <= GLYPH_ASCII_LAST) {
            atlas->fonts[font_id].bake_failed = true;
        }
        return false;
    }
    g->advance = (float)advance;
    g->state = (cp == ' ' || cp == 0x00A0u) ? GLYPH_EMPTY : GLYPH_METRICS;
    return true;
}

static bool glyph_bake_one(GlyphAtlas *atlas, uint16_t font_id, GlyphFontPrepareFn prepare_fn,
                           void *prepare_ctx, TTF_Font **io_font, uint32_t cp, BakedGlyph *g) {
    if (!glyph_ensure_metrics(atlas, font_id, prepare_fn, prepare_ctx, io_font, cp, g)) {
        return false;
    }
    if (g->state == GLYPH_BAKED || g->state == GLYPH_EMPTY) {
        return true;
    }
    if (atlas->text_page_full) {
        return false;
    }
    if (*io_font == NULL) {
        *io_font = prepare_fn(prepare_ctx, font_id);
        if (*io_font == NULL) {
            return false;
        }
    }
    SDL_Color white = {255, 255, 255, 255};
    SDL_Surface *raw = TTF_RenderGlyph_Blended(*io_font, cp, white);
    SDL_Surface *rgba = (raw != NULL) ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : NULL;
    SDL_DestroySurface(raw);
    if (rgba == NULL) {
        return false;
    }
    SDL_Rect bounds = glyph_alpha_bounds(rgba, 0);
    if (bounds.w > 0 && bounds.h > 0) {
        int ax = 0;
        int ay = 0;
        if (!glyph_shelf_alloc(atlas, bounds.w, bounds.h, &ax, &ay) ||
            !glyph_stage_alpha(atlas, rgba, bounds, ax, ay)) {
            SDL_DestroySurface(rgba);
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

static bool glyph_text_is_simple_ltr(StrSlice text) {
    size_t pos = 0;
    while (pos < text.len) {
        uint8_t b = (uint8_t)text.ptr[pos];
        if (b < 0x80u) {
            if (b < GLYPH_ASCII_FIRST || b > GLYPH_ASCII_LAST) {
                return false;
            }
            pos++;
            continue;
        }
        uint32_t cp = 0;
        size_t n = utf8_decode(text.ptr, text.len, pos, &cp);
        if (n == 0 || !glyph_cp_is_simple_ltr(cp)) {
            return false;
        }
        pos += n;
    }
    return true;
}

static size_t glyph_next_cp(StrSlice text, size_t pos, uint32_t *out_cp) {
    uint8_t b = (uint8_t)text.ptr[pos];
    if (b < 0x80u) {
        *out_cp = b;
        return 1u;
    }
    return utf8_decode(text.ptr, text.len, pos, out_cp);
}

bool glyph_atlas_measure_text(GlyphAtlas *atlas, uint16_t font_id, GlyphFontPrepareFn prepare_fn,
                              void *prepare_ctx, StrSlice text, float *out_w) {
    if (atlas == NULL || prepare_fn == NULL || out_w == NULL || font_id >= GLYPH_MAX_FONTS) {
        return false;
    }
    if (text.len == 0) {
        *out_w = 0.0f;
        return true;
    }
    if (atlas->fonts[font_id].bake_failed || !glyph_text_is_simple_ltr(text)) {
        return false;
    }
    TTF_Font *font = NULL;
    float width = 0.0f;
    size_t pos = 0;
    while (pos < text.len) {
        uint32_t cp = 0;
        size_t n = glyph_next_cp(text, pos, &cp);
        BakedGlyph *g = glyph_slot_for(atlas, font_id, cp, true);
        if (g == NULL || !glyph_bake_one(atlas, font_id, prepare_fn, prepare_ctx, &font, cp, g)) {
            return false;
        }
        width += g->advance;
        pos += n;
    }
    *out_w = width;
    return true;
}

bool glyph_atlas_queue_text(GlyphAtlas *atlas, uint16_t font_id, GlyphFontPrepareFn prepare_fn,
                            void *prepare_ctx, StrSlice text, SDL_FColor color, float x, float y) {
    if (atlas == NULL || prepare_fn == NULL || font_id >= GLYPH_MAX_FONTS || text.len == 0) {
        return false;
    }
    if (atlas->fonts[font_id].bake_failed || !glyph_text_is_simple_ltr(text)) {
        return false;
    }
    SDL_Texture *text_page = glyph_ensure_text_page(atlas);
    if (text_page == NULL) {
        atlas->fonts[font_id].bake_failed = true;
        return false;
    }
    TTF_Font *font = NULL;
    size_t pos = 0;
    while (pos < text.len) {
        uint32_t cp = 0;
        size_t n = glyph_next_cp(text, pos, &cp);
        BakedGlyph *g = glyph_slot_for(atlas, font_id, cp, true);
        if (g == NULL || !glyph_bake_one(atlas, font_id, prepare_fn, prepare_ctx, &font, cp, g)) {
            return false;
        }
        pos += n;
    }
    float pen_x = x;
    pos = 0;
    while (pos < text.len) {
        uint32_t cp = 0;
        size_t n = glyph_next_cp(text, pos, &cp);
        const BakedGlyph *g = glyph_slot_for(atlas, font_id, cp, false);
        if (g != NULL && g->state == GLYPH_BAKED) {
            SDL_FRect dst = {pen_x + g->offset_x, y + g->offset_y, g->src.w, g->src.h};
            glyph_atlas_queue_texture_tinted(atlas, text_page, g->src, dst, color);
        }
        if (g != NULL) {
            pen_x += g->advance;
        }
        pos += n;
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
    if (atlas->raster_left <= 0 || !glyph_ensure_emoji_cache(atlas)) {
        if (atlas->raster_left <= 0) {
            *out_needs_frame = true;
        }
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
    if ((atlas->cache == NULL || !atlas_cache_lookup(atlas->cache, cluster, &cell)) &&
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
    if (atlas == NULL) {
        return;
    }
    glyph_atlas_upload_pending(atlas);
    if (atlas->quad_count == 0) {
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
