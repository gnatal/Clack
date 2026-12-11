#include "ui/text.h"

#include <SDL3_ttf/SDL_ttf.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "ui/text_cache.h"
#include "ui/theme.h"

// Tried in order when no --font is given.
static const char *const FONT_CANDIDATES[] = {
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/Helvetica.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    // Noto-only Linux installs (Debian/Ubuntu, Arch, Fedora layouts).
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "C:/Windows/Fonts/segoeui.ttf",
};

// Wide-coverage font used for glyphs the primary font lacks (accents, CJK...).
static const char *const FALLBACK_CANDIDATES[] = {
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "C:/Windows/Fonts/seguisym.ttf",  // Segoe UI Symbol: arrows, math, dingbats.
};

// Monospace font for inline code and fenced code blocks (Part 12).
static const char *const MONO_CANDIDATES[] = {
    "/System/Library/Fonts/SFNSMono.ttf",
    "/System/Library/Fonts/Menlo.ttc",
    "/System/Library/Fonts/Monaco.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/truetype/noto/NotoMono-Regular.ttf",
    "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/liberation-mono/LiberationMono-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    "C:/Windows/Fonts/consola.ttf",
};

// Direct-mapped cache of word widths (physical pixels). Keys are compared in
// full; longer strings are measured every time.
#define WIDTH_CACHE_SLOTS     8192u
#define WIDTH_CACHE_KEY_BYTES 40u

typedef struct {
    uint32_t hash;
    uint8_t len;  // 0 = empty slot.
    uint8_t font_id;
    float width_px;
    char bytes[WIDTH_CACHE_KEY_BYTES];
} WidthSlot;

typedef struct {
    TTF_Font *primary;
    TTF_Font *fallback;  // Opened lazily on first non-ASCII text to keep cold start < 150 ms.
    float point_size;
    bool fallback_tried;
} UiFont;

struct UiText {
    TTF_TextEngine *engine;
    const char *fallback_path;  // Static candidate path; may be NULL.
    UiFont fonts[FONT_ID_COUNT];
    TextCache *cache;  // Shaped TTF_Text objects; must die before engine/fonts.
    WidthSlot *widths;  // WIDTH_CACHE_SLOTS (heap).
    GlyphAtlas *atlas;
    float density;
    float zoom;         // Logical UI text scale (Part 11: 0.75..1.50).
};

static void ui_text_destroy_cached(void *value, void *userdata) {
    (void)userdata;
    TTF_DestroyText(value);
}

static const char *ui_text_pick_existing(const char *const *candidates, size_t count) {
    for (size_t i = 0; i < count; i++) {
        SDL_PathInfo info;
        if (SDL_GetPathInfo(candidates[i], &info) && info.type == SDL_PATHTYPE_FILE) {
            return candidates[i];
        }
    }
    return NULL;
}

static ErrCode ui_font_open(UiFont *font, const char *path,
                            float point_size, float density, TTF_FontStyleFlags style) {
    font->point_size = point_size;
    font->primary = TTF_OpenFont(path, point_size * density);
    if (font->primary == NULL) {
        LOG_ERROR("could not open font '%s': %s", path, SDL_GetError());
        return ERR_IO;
    }
    if (style != TTF_STYLE_NORMAL) {
        TTF_SetFontStyle(font->primary, style);
    }
    return ERR_OK;
}

static bool ui_str_has_non_ascii(StrSlice s) {
    for (size_t i = 0; i < s.len; i++) {
        if ((uint8_t)s.ptr[i] >= 0x80u) {
            return true;
        }
    }
    return false;
}

static void ui_font_ensure_fallback(UiText *text, uint16_t font_id) {
    if (font_id >= FONT_ID_COUNT || text->fallback_path == NULL) {
        return;
    }
    UiFont *font = &text->fonts[font_id];
    if (font->fallback_tried) {
        return;
    }
    font->fallback_tried = true;
    font->fallback = TTF_OpenFont(text->fallback_path, font->point_size * text->zoom * text->density);
    if (font->fallback != NULL) {
        TTF_AddFallbackFont(font->primary, font->fallback);
    }
}

static void ui_font_close(UiFont *font) {
    if (font->primary != NULL) {
        TTF_CloseFont(font->primary);
        font->primary = NULL;
    }
    if (font->fallback != NULL) {
        TTF_CloseFont(font->fallback);
        font->fallback = NULL;
    }
}

ErrCode ui_text_create(SDL_Renderer *renderer, const char *font_path, float density,
                       UiText **out_text) {
    if (renderer == NULL || out_text == NULL || density <= 0.0f) {
        return ERR_INVALID_ARG;
    }
    const char *path = font_path;
    if (path == NULL) {
        path = ui_text_pick_existing(FONT_CANDIDATES, SDL_arraysize(FONT_CANDIDATES));
    }
    if (path == NULL) {
        LOG_ERROR("no usable font found; pass one with --font <path.ttf>");
        return ERR_IO;
    }
    const char *fallback = ui_text_pick_existing(FALLBACK_CANDIDATES, SDL_arraysize(FALLBACK_CANDIDATES));

    UiText *text = calloc(1, sizeof(*text));
    if (text == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    text->density = density;
    text->zoom = 1.0f;
    text->fallback_path = fallback;
    ErrCode err = ERR_OK;
    text->engine = TTF_CreateRendererTextEngine(renderer);
    if (text->engine == NULL) {
        err = ERR_IO;
        goto cleanup;
    }
    err = text_cache_create(ui_text_destroy_cached, NULL, &text->cache);
    if (err != ERR_OK) {
        goto cleanup;
    }
    text->widths = calloc(WIDTH_CACHE_SLOTS, sizeof(WidthSlot));
    if (text->widths == NULL) {
        err = ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    err = glyph_atlas_create(renderer, &text->atlas);
    if (err != ERR_OK) {
        goto cleanup;
    }
    const char *mono = ui_text_pick_existing(MONO_CANDIDATES, SDL_arraysize(MONO_CANDIDATES));
    if (mono == NULL) {
        mono = path;
    }
    err = ui_font_open(&text->fonts[FONT_ID_BODY], path, FONT_SIZE_BODY, density, TTF_STYLE_NORMAL);
    if (err == ERR_OK) {
        err = ui_font_open(&text->fonts[FONT_ID_BOLD], path, FONT_SIZE_BODY, density, TTF_STYLE_BOLD);
    }
    if (err == ERR_OK) {
        err = ui_font_open(&text->fonts[FONT_ID_SMALL], path, FONT_SIZE_SMALL, density, TTF_STYLE_NORMAL);
    }
    if (err == ERR_OK) {
        err = ui_font_open(&text->fonts[FONT_ID_TITLE], path, FONT_SIZE_TITLE, density, TTF_STYLE_BOLD);
    }
    if (err == ERR_OK) {
        err = ui_font_open(&text->fonts[FONT_ID_HEADING], path, FONT_SIZE_HEADING, density, TTF_STYLE_BOLD);
    }
    if (err == ERR_OK) {
        err = ui_font_open(&text->fonts[FONT_ID_SMALL_BOLD], path, FONT_SIZE_SMALL, density, TTF_STYLE_BOLD);
    }
    if (err == ERR_OK) {
        err = ui_font_open(&text->fonts[FONT_ID_ITALIC], path, FONT_SIZE_BODY, density, TTF_STYLE_ITALIC);
    }
    if (err == ERR_OK) {
        err = ui_font_open(&text->fonts[FONT_ID_BOLD_ITALIC], path, FONT_SIZE_BODY, density,
                           TTF_STYLE_BOLD | TTF_STYLE_ITALIC);
    }
    if (err == ERR_OK) {
        err = ui_font_open(&text->fonts[FONT_ID_MONO], mono, FONT_SIZE_BODY - 1.0f, density,
                           TTF_STYLE_NORMAL);
    }
    LOG_INFO("using font %s", path);

cleanup:
    if (err != ERR_OK) {
        ui_text_destroy(&text);
        return err;
    }
    *out_text = text;
    return ERR_OK;
}

void ui_text_destroy(UiText **text) {
    if (text == NULL || *text == NULL) {
        return;
    }
    UiText *t = *text;
    // Cached TTF_Text objects reference the engine and fonts: free them first.
    text_cache_destroy(&t->cache);
    glyph_atlas_destroy(&t->atlas);
    free(t->widths);
    t->widths = NULL;
    for (size_t i = 0; i < FONT_ID_COUNT; i++) {
        ui_font_close(&t->fonts[i]);
    }
    if (t->engine != NULL) {
        TTF_DestroyRendererTextEngine(t->engine);
        t->engine = NULL;
    }
    free(t);
    *text = NULL;
}

static void ui_text_resize_fonts(UiText *text) {
    text_cache_clear(text->cache);
    glyph_atlas_clear_fonts(text->atlas);
    memset(text->widths, 0, WIDTH_CACHE_SLOTS * sizeof(WidthSlot));
    float scale = text->zoom * text->density;
    for (size_t i = 0; i < FONT_ID_COUNT; i++) {
        UiFont *font = &text->fonts[i];
        TTF_SetFontSize(font->primary, font->point_size * scale);
        if (font->fallback != NULL) {
            TTF_SetFontSize(font->fallback, font->point_size * scale);
        }
    }
}

ErrCode ui_text_set_density(UiText *text, float density) {
    if (text == NULL || density <= 0.0f) {
        return ERR_INVALID_ARG;
    }
    if (density == text->density) {
        return ERR_OK;  // Resizes also report pixel-size changes; nothing to do.
    }
    text->density = density;
    // Cached texts would re-shape themselves lazily, but at the old metrics
    // until then; dropping them keeps measurement and drawing consistent.
    ui_text_resize_fonts(text);
    return ERR_OK;
}

float ui_text_density(const UiText *text) {
    return text->density;
}

ErrCode ui_text_set_zoom(UiText *text, float zoom) {
    if (text == NULL || zoom <= 0.0f) {
        return ERR_INVALID_ARG;
    }
    if (zoom == text->zoom) {
        return ERR_OK;
    }
    text->zoom = zoom;
    ui_text_resize_fonts(text);
    return ERR_OK;
}

static TTF_Font *ui_text_font(UiText *text, uint16_t font_id) {
    if (font_id >= FONT_ID_COUNT) {
        font_id = FONT_ID_BODY;
    }
    return text->fonts[font_id].primary;
}

void ui_text_measure_px(UiText *text, uint16_t font_id, StrSlice str, float *out_w, float *out_h) {
    uint16_t font_key = (font_id < FONT_ID_COUNT) ? font_id : FONT_ID_BODY;
    if (ui_str_has_non_ascii(str)) {
        ui_font_ensure_fallback(text, font_key);
    }
    TTF_Font *font = ui_text_font(text, font_key);
    int w = 0;
    if (str.len > 0) {
        TTF_GetStringSize(font, str.ptr, str.len, &w, NULL);
    }
    // Use the font's line height (not the glyph box) so every line of a
    // given font has the same height regardless of its characters.
    *out_w = (float)w;
    *out_h = (float)TTF_GetFontHeight(font);
}

Clay_Dimensions ui_text_measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *userdata) {
    UiText *ui = userdata;
    Clay_Dimensions dims = {0};
    if (ui == NULL || text.length < 0) {
        return dims;
    }
    float w = 0.0f;
    float h = 0.0f;
    ui_text_measure_px(ui, config->fontId, str_make(text.chars, (size_t)text.length), &w, &h);
    dims.width = w / ui->density;
    dims.height = h / ui->density;
    return dims;
}

static Uint8 ui_color_channel(float value) {
    if (value <= 0.0f) {
        return 0;
    }
    return (value >= 255.0f) ? 255 : (Uint8)value;
}

void ui_text_draw_px(UiText *text, uint16_t font_id, StrSlice str, Clay_Color color, float x, float y) {
    if (str.len == 0) {
        return;
    }
    uint16_t font_key = (font_id < FONT_ID_COUNT) ? font_id : FONT_ID_BODY;
    TTF_Font *font = ui_text_font(text, font_key);
    SDL_FColor fc = {color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f};
    // Fast path (Part 7): batch printable ASCII runs directly into the unified
    // GPU glyph atlas so message headers, timestamps, bodies, and emoji submit
    // together via minimal SDL_RenderGeometry calls.
    if (glyph_atlas_queue_ascii_text(text->atlas, font_key, font, str, fc, x, y)) {
        return;
    }
    // Fallback for complex Unicode / RTL / CJK shaping: flush the atlas first
    // to preserve draw order, then render via cached TTF_Text.
    glyph_atlas_flush(text->atlas);
    ui_font_ensure_fallback(text, font_key);
    TTF_Text *line = text_cache_get(text->cache, font_key, str);
    bool is_cached = (line != NULL);
    if (!is_cached) {
        line = TTF_CreateText(text->engine, font, str.ptr, str.len);
        if (line == NULL) {
            return;
        }
        is_cached = (text_cache_put(text->cache, font_key, str, line) == ERR_OK);
    }
    TTF_SetTextColor(line, ui_color_channel(color.r), ui_color_channel(color.g),
                     ui_color_channel(color.b), ui_color_channel(color.a));
    TTF_DrawRendererText(line, x, y);
    if (!is_cached) {
        TTF_DestroyText(line);  // Too long to cache (e.g. a long draft).
    }
}

static uint32_t ui_text_hash(uint16_t font_id, StrSlice str) {
    uint32_t h = 2166136261u ^ font_id;
    for (size_t i = 0; i < str.len; i++) {
        h ^= (uint8_t)str.ptr[i];
        h *= 16777619u;
    }
    return h;
}

float ui_text_width_pt(UiText *text, uint16_t font_id, StrSlice str) {
    if (str.len == 0) {
        return 0.0f;
    }
    uint16_t font_key = (font_id < FONT_ID_COUNT) ? font_id : FONT_ID_BODY;
    bool is_cacheable = str.len <= WIDTH_CACHE_KEY_BYTES;
    uint32_t hash = ui_text_hash(font_key, str);
    WidthSlot *slot = &text->widths[hash & (WIDTH_CACHE_SLOTS - 1u)];
    if (is_cacheable && slot->len == str.len && slot->hash == hash && slot->font_id == font_key &&
        memcmp(slot->bytes, str.ptr, str.len) == 0) {
        return slot->width_px / text->density;
    }
    float w = 0.0f;
    float h = 0.0f;
    ui_text_measure_px(text, font_key, str, &w, &h);
    if (is_cacheable) {
        slot->hash = hash;
        slot->len = (uint8_t)str.len;
        slot->font_id = (uint8_t)font_key;
        slot->width_px = w;
        memcpy(slot->bytes, str.ptr, str.len);
    }
    return w / text->density;
}

float ui_text_line_height_pt(UiText *text, uint16_t font_id) {
    return (float)TTF_GetFontHeight(ui_text_font(text, font_id)) / text->density;
}

GlyphAtlas *ui_text_atlas(UiText *text) {
    return text->atlas;
}

TextCacheStats ui_text_cache_stats(const UiText *text) {
    return text_cache_stats(text->cache);
}
