#ifndef CLACK_UI_TEXT_CACHE_H
#define CLACK_UI_TEXT_CACHE_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Bounded cache of shaped text objects, keyed by (font id, exact bytes).
//
// Why: SDL_ttf keeps glyph bitmaps in its atlas across frames, but creating a
// TTF_Text re-runs shaping (HarfBuzz) and rebuilds draw sequences, with
// several mallocs per string, every frame. Caching the TTF_Text skips all of
// that for unchanged strings.
//
// Layout: set-associative, TEXT_CACHE_SETS x TEXT_CACHE_WAYS slots with keys
// stored inline. One allocation at creation and none afterwards. Each lookup
// probes one set (4 slots) and compares full bytes, so hash collisions are
// harmless. A full set evicts its least recently used slot.
//
// Values are opaque (void *) and released through the destroy callback, which
// keeps this module free of SDL_ttf and unit-testable.

#define TEXT_CACHE_SETS          64u
#define TEXT_CACHE_WAYS          4u
#define TEXT_CACHE_CAPACITY      (TEXT_CACHE_SETS * TEXT_CACHE_WAYS)
// Longer strings are not cached (callers draw them uncached). One wrapped
// chat line is well below this.
#define TEXT_CACHE_MAX_KEY_BYTES 512u

typedef void (*TextCacheDestroyFn)(void *value, void *userdata);

typedef struct {
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    size_t count;
} TextCacheStats;

typedef struct TextCache TextCache;

ErrCode text_cache_create(TextCacheDestroyFn destroy, void *userdata, TextCache **out_cache);
// Releases every cached value through the destroy callback, then frees.
void text_cache_destroy(TextCache **cache);

// Returns the cached value or NULL. A hit marks the entry most recently used.
void *text_cache_get(TextCache *cache, uint16_t font_id, StrSlice text);
// Stores a value for a key that is not cached yet. On ERR_OK the cache owns
// `value`. On failure (key too long or empty) the caller still owns it.
ErrCode text_cache_put(TextCache *cache, uint16_t font_id, StrSlice text, void *value);
// Releases every value (e.g. when fonts are resized).
void text_cache_clear(TextCache *cache);

TextCacheStats text_cache_stats(const TextCache *cache);

#endif
