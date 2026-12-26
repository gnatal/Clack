#include "ui/render/text.h"

#include <SDL3_ttf/SDL_ttf.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/unicode.h"
#include "ui/model/layout/text_cache.h"
#include "ui/theme/theme.h"

static const char *const FONT_CANDIDATES[] = {
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/Helvetica.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf",
    "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
    "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "C:/Windows/Fonts/segoeui.ttf",
};

static const char *const FALLBACK_CANDIDATES[] = {
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf",
    "C:/Windows/Fonts/seguisym.ttf",
};

static const char *const MONO_CANDIDATES[] = {
    "/System/Library/Fonts/SFNSMono.ttf",
    "/System/Library/Fonts/Menlo.ttc",
    "/System/Library/Fonts/Monaco.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf",
    "/usr/share/fonts/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/truetype/noto/NotoMono-Regular.ttf",
    "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/google-noto-vf/NotoSansMono[wght].ttf",
    "/usr/share/fonts/liberation-mono/LiberationMono-Regular.ttf",
    "/usr/share/fonts/liberation-mono-fonts/LiberationMono-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    "C:/Windows/Fonts/consola.ttf",
};

#define WIDTH_CACHE_SLOTS     512u
#define WIDTH_CACHE_KEY_BYTES 40u
#define UI_FONT_PATH_BYTES    1024u

typedef struct {
    uint32_t hash;
    uint8_t len;
    uint8_t font_id;
    float width_px;
    char bytes[WIDTH_CACHE_KEY_BYTES];
} WidthSlot;

typedef struct {
    SDL_Texture *texture;
    float width;
    float height;
} UiCachedLine;

struct UiText {
    SDL_Renderer *renderer;
    const char *fallback_path;
    char path[UI_FONT_PATH_BYTES];
    char mono_path[UI_FONT_PATH_BYTES];
    TTF_Font *primary;
    TTF_Font *mono;
    TTF_Font *fallback;
    bool mono_tried;
    bool fallback_tried;
    bool fallback_attached_primary;
    bool fallback_attached_mono;
    uint16_t active_primary_id;
    float line_heights[FONT_ID_COUNT];
    TextCache *cache;
    WidthSlot *widths;
    GlyphAtlas *atlas;
    float density;
    float zoom;
};

static void ui_text_destroy_cached(void *value, void *userdata) {
    (void)userdata;
    UiCachedLine *line = value;
    if (line != NULL) {
        SDL_DestroyTexture(line->texture);
        free(line);
    }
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

typedef struct {
    uint16_t id;
    float point_size;
    TTF_FontStyleFlags style;
} UiFontSpec;

static const UiFontSpec UI_FONT_SPECS[] = {
    {FONT_ID_BODY, FONT_SIZE_BODY, TTF_STYLE_NORMAL},
    {FONT_ID_BOLD, FONT_SIZE_BODY, TTF_STYLE_BOLD},
    {FONT_ID_SMALL, FONT_SIZE_SMALL, TTF_STYLE_NORMAL},
    {FONT_ID_TITLE, FONT_SIZE_TITLE, TTF_STYLE_BOLD},
    {FONT_ID_HEADING, FONT_SIZE_HEADING, TTF_STYLE_BOLD},
    {FONT_ID_SMALL_BOLD, FONT_SIZE_SMALL, TTF_STYLE_BOLD},
    {FONT_ID_ITALIC, FONT_SIZE_BODY, TTF_STYLE_ITALIC},
    {FONT_ID_BOLD_ITALIC, FONT_SIZE_BODY, TTF_STYLE_BOLD | TTF_STYLE_ITALIC},
    {FONT_ID_MONO, FONT_SIZE_BODY - 1.0f, TTF_STYLE_NORMAL},
};

static const UiFontSpec *ui_font_spec(uint16_t font_id) {
    for (size_t i = 0; i < SDL_arraysize(UI_FONT_SPECS); i++) {
        if (UI_FONT_SPECS[i].id == font_id) {
            return &UI_FONT_SPECS[i];
        }
    }
    return &UI_FONT_SPECS[0];
}

static TTF_Font *ui_text_prepare_font(void *userdata, uint16_t font_id) {
    UiText *text = userdata;
    if (font_id >= FONT_ID_COUNT) {
        font_id = FONT_ID_BODY;
    }
    const UiFontSpec *spec = ui_font_spec(font_id);
    float px_size = spec->point_size * text->zoom * text->density;
    if (font_id == FONT_ID_MONO && strcmp(text->mono_path, text->path) != 0) {
        if (text->mono == NULL && !text->mono_tried) {
            text->mono_tried = true;
            text->mono = TTF_OpenFont(text->mono_path, px_size);
        }
        if (text->mono != NULL) {
            if (text->line_heights[FONT_ID_MONO] <= 0.0f) {
                text->line_heights[FONT_ID_MONO] = (float)TTF_GetFontHeight(text->mono);
            }
            if (text->fallback != NULL && text->fallback_attached_mono) {
                TTF_SetFontSize(text->fallback, px_size);
            }
            return text->mono;
        }
    }
    if (text->active_primary_id != font_id) {
        TTF_SetFontSize(text->primary, px_size);
        TTF_SetFontStyle(text->primary, spec->style);
        text->active_primary_id = font_id;
    }
    if (text->fallback != NULL && text->fallback_attached_primary) {
        TTF_SetFontSize(text->fallback, px_size);
    }
    if (text->line_heights[font_id] <= 0.0f) {
        text->line_heights[font_id] = (float)TTF_GetFontHeight(text->primary);
    }
    return text->primary;
}

static bool ui_str_has_non_ascii(StrSlice s) {
    for (size_t i = 0; i < s.len; i++) {
        if ((uint8_t)s.ptr[i] >= 0x80u) {
            return true;
        }
    }
    return false;
}

static bool ui_font_needs_fallback(TTF_Font *font, StrSlice str) {
    size_t pos = 0;
    while (pos < str.len) {
        uint8_t b = (uint8_t)str.ptr[pos];
        if (b < 0x80u) {
            pos++;
            continue;
        }
        uint32_t cp = 0;
        size_t n = utf8_decode(str.ptr, str.len, pos, &cp);
        if (n == 0) {
            break;
        }
        if (!TTF_FontHasGlyph(font, cp)) {
            return true;
        }
        pos += n;
    }
    return false;
}

static void ui_text_ensure_fallback(UiText *text, uint16_t font_id, TTF_Font *font, StrSlice str) {
    if (text->fallback_path == NULL || !ui_str_has_non_ascii(str) || !ui_font_needs_fallback(font, str)) {
        return;
    }
    const UiFontSpec *spec = ui_font_spec(font_id);
    float px_size = spec->point_size * text->zoom * text->density;
    if (text->fallback == NULL && !text->fallback_tried) {
        text->fallback_tried = true;
        text->fallback = TTF_OpenFont(text->fallback_path, px_size);
    }
    if (text->fallback == NULL) {
        return;
    }
    TTF_SetFontSize(text->fallback, px_size);
    if (font == text->mono && !text->fallback_attached_mono) {
        TTF_AddFallbackFont(text->mono, text->fallback);
        text->fallback_attached_mono = true;
    } else if (font == text->primary && !text->fallback_attached_primary) {
        TTF_AddFallbackFont(text->primary, text->fallback);
        text->fallback_attached_primary = true;
    }
}

static float ui_text_line_height_px(UiText *text, uint16_t font_id) {
    if (font_id >= FONT_ID_COUNT) {
        font_id = FONT_ID_BODY;
    }
    if (text->line_heights[font_id] <= 0.0f) {
        TTF_Font *font = ui_text_prepare_font(text, font_id);
        text->line_heights[font_id] = (float)TTF_GetFontHeight(font);
    }
    return text->line_heights[font_id];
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
    text->renderer = renderer;
    text->density = density;
    text->zoom = 1.0f;
    text->fallback_path = fallback;
    text->active_primary_id = FONT_ID_BODY;
    ErrCode err = ERR_OK;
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
    if (SDL_strlcpy(text->path, path, sizeof(text->path)) >= sizeof(text->path) ||
        SDL_strlcpy(text->mono_path, mono, sizeof(text->mono_path)) >= sizeof(text->mono_path)) {
        err = ERR_INVALID_ARG;
        goto cleanup;
    }
    text->primary = TTF_OpenFont(path, FONT_SIZE_BODY * density);
    if (text->primary == NULL) {
        LOG_ERROR("could not open font '%s': %s", path, SDL_GetError());
        err = ERR_IO;
        goto cleanup;
    }
    text->line_heights[FONT_ID_BODY] = (float)TTF_GetFontHeight(text->primary);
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
    text_cache_destroy(&t->cache);
    glyph_atlas_destroy(&t->atlas);
    free(t->widths);
    t->widths = NULL;
    if (t->primary != NULL) {
        TTF_CloseFont(t->primary);
        t->primary = NULL;
    }
    if (t->mono != NULL) {
        TTF_CloseFont(t->mono);
        t->mono = NULL;
    }
    if (t->fallback != NULL) {
        TTF_CloseFont(t->fallback);
        t->fallback = NULL;
    }
    free(t);
    *text = NULL;
}

static void ui_text_resize_fonts(UiText *text) {
    if (text->cache != NULL) {
        text_cache_clear(text->cache);
    }
    glyph_atlas_clear_fonts(text->atlas);
    memset(text->widths, 0, WIDTH_CACHE_SLOTS * sizeof(WidthSlot));
    memset(text->line_heights, 0, sizeof(text->line_heights));
    text->active_primary_id = FONT_ID_COUNT;
    if (text->mono != NULL) {
        TTF_SetFontSize(text->mono, (FONT_SIZE_BODY - 1.0f) * text->zoom * text->density);
    }
}

ErrCode ui_text_set_density(UiText *text, float density) {
    if (text == NULL || density <= 0.0f) {
        return ERR_INVALID_ARG;
    }
    if (density == text->density) {
        return ERR_OK;
    }
    text->density = density;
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

void ui_text_measure_px(UiText *text, uint16_t font_id, StrSlice str, float *out_w, float *out_h) {
    uint16_t font_key = (font_id < FONT_ID_COUNT) ? font_id : FONT_ID_BODY;
    float w = 0.0f;
    if (glyph_atlas_measure_text(text->atlas, font_key, ui_text_prepare_font, text, str, &w)) {
        *out_w = w;
        *out_h = ui_text_line_height_px(text, font_key);
        return;
    }
    TTF_Font *font = ui_text_prepare_font(text, font_key);
    ui_text_ensure_fallback(text, font_key, font, str);
    int iw = 0;
    if (str.len > 0) {
        TTF_GetStringSize(font, str.ptr, str.len, &iw, NULL);
    }
    *out_w = (float)iw;
    *out_h = ui_text_line_height_px(text, font_key);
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

static UiCachedLine *ui_text_render_line(UiText *text, uint16_t font_key, StrSlice str) {
    TTF_Font *font = ui_text_prepare_font(text, font_key);
    ui_text_ensure_fallback(text, font_key, font, str);
    SDL_Color white = {255, 255, 255, 255};
    SDL_Surface *surf = TTF_RenderText_Blended(font, str.ptr, str.len, white);
    if (surf == NULL) {
        return NULL;
    }
    SDL_Texture *tex = SDL_CreateTextureFromSurface(text->renderer, surf);
    float w = (float)surf->w;
    float h = (float)surf->h;
    SDL_DestroySurface(surf);
    if (tex == NULL) {
        return NULL;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    UiCachedLine *line = calloc(1, sizeof(*line));
    if (line == NULL) {
        SDL_DestroyTexture(tex);
        return NULL;
    }
    line->texture = tex;
    line->width = w;
    line->height = h;
    return line;
}

static void ui_text_draw_run(UiText *text, uint16_t font_key, StrSlice str, Clay_Color color, float x, float y) {
    SDL_FColor fc = {color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f};
    if (glyph_atlas_queue_text(text->atlas, font_key, ui_text_prepare_font, text, str, fc, x, y)) {
        return;
    }
    glyph_atlas_flush(text->atlas);
    if (text->cache == NULL) {
        (void)text_cache_create(ui_text_destroy_cached, NULL, &text->cache);
    }
    UiCachedLine *line = (text->cache != NULL) ? text_cache_get(text->cache, font_key, str) : NULL;
    bool is_cached = (line != NULL);
    if (!is_cached) {
        line = ui_text_render_line(text, font_key, str);
        if (line == NULL) {
            return;
        }
        is_cached = (text->cache != NULL && text_cache_put(text->cache, font_key, str, line) == ERR_OK);
    }
    SDL_SetTextureColorMod(line->texture, ui_color_channel(color.r), ui_color_channel(color.g),
                           ui_color_channel(color.b));
    SDL_SetTextureAlphaMod(line->texture, ui_color_channel(color.a));
    SDL_FRect dst = {x, y, line->width, line->height};
    SDL_RenderTexture(text->renderer, line->texture, NULL, &dst);
    if (!is_cached) {
        ui_text_destroy_cached(line, NULL);
    }
}

#define UI_BIDI_MAX_RUNS 32u

typedef struct {
    size_t start;
    size_t len;
    bool is_rtl;
    bool is_boundary;
} UiBidiRun;

static int ui_bidi_dir(uint32_t cp) {
    BidiClass c = unicode_bidi_class(cp);
    if (c == BIDI_RTL) {
        return 1;
    }
    return (c == BIDI_LTR || c == BIDI_NUMBER) ? 0 : -1;
}

static int ui_bidi_next_strong(StrSlice str, size_t pos, int fallback) {
    while (pos < str.len) {
        uint32_t cp = 0;
        size_t n = utf8_decode(str.ptr, str.len, pos, &cp);
        if (n == 0) {
            break;
        }
        int dir = ui_bidi_dir(cp);
        if (dir >= 0) {
            return dir;
        }
        pos += n;
    }
    return fallback;
}

static bool ui_bidi_split(StrSlice str, UiBidiRun *runs, size_t *out_count, bool *out_is_rtl) {
    int paragraph = ui_bidi_next_strong(str, 0, 0);
    int prev = paragraph;
    size_t count = 0;
    bool has_ltr = false;
    bool has_rtl = false;
    size_t pos = 0;
    while (pos < str.len) {
        uint32_t cp = 0;
        size_t n = utf8_decode(str.ptr, str.len, pos, &cp);
        if (n == 0) {
            break;
        }
        int dir = ui_bidi_dir(cp);
        bool is_boundary = false;
        if (dir < 0) {
            int next = ui_bidi_next_strong(str, pos + n, paragraph);
            is_boundary = next != prev;
            dir = is_boundary ? paragraph : prev;
        } else {
            prev = dir;
        }
        has_ltr = has_ltr || dir == 0;
        has_rtl = has_rtl || dir == 1;
        if (count > 0 && runs[count - 1u].is_rtl == (dir == 1) && runs[count - 1u].is_boundary == is_boundary) {
            runs[count - 1u].len += n;
        } else if (count < UI_BIDI_MAX_RUNS) {
            runs[count++] = (UiBidiRun){.start = pos, .len = n, .is_rtl = dir == 1, .is_boundary = is_boundary};
        } else {
            return false;
        }
        pos += n;
    }
    *out_count = count;
    *out_is_rtl = paragraph == 1;
    return has_ltr && has_rtl;
}

static bool ui_text_draw_bidi(UiText *text, uint16_t font_key, StrSlice str, Clay_Color color,
                              float x, float y) {
    UiBidiRun runs[UI_BIDI_MAX_RUNS];
    size_t count = 0;
    bool is_rtl = false;
    if (!ui_str_has_non_ascii(str) || !ui_bidi_split(str, runs, &count, &is_rtl)) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        const UiBidiRun *run = &runs[is_rtl ? count - 1u - i : i];
        StrSlice part = str_make(&str.ptr[run->start], run->len);
        float w = 0.0f;
        float h = 0.0f;
        ui_text_measure_px(text, font_key, part, &w, &h);
        ui_text_draw_run(text, font_key, part, color, x, y);
        x += w;
    }
    return true;
}

void ui_text_draw_px(UiText *text, uint16_t font_id, StrSlice str, Clay_Color color, float x, float y) {
    if (str.len == 0) {
        return;
    }
    uint16_t font_key = (font_id < FONT_ID_COUNT) ? font_id : FONT_ID_BODY;
    if (ui_text_draw_bidi(text, font_key, str, color, x, y)) {
        return;
    }
    ui_text_draw_run(text, font_key, str, color, x, y);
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
    return ui_text_line_height_px(text, font_id) / text->density;
}

GlyphAtlas *ui_text_atlas(UiText *text) {
    return text->atlas;
}

TextCacheStats ui_text_cache_stats(const UiText *text) {
    TextCacheStats empty = {0};
    return (text->cache != NULL) ? text_cache_stats(text->cache) : empty;
}
