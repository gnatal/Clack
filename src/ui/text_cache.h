#ifndef CLACK_UI_TEXT_CACHE_H
#define CLACK_UI_TEXT_CACHE_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define TEXT_CACHE_SETS          64u
#define TEXT_CACHE_WAYS          4u
#define TEXT_CACHE_CAPACITY      (TEXT_CACHE_SETS * TEXT_CACHE_WAYS)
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
void text_cache_destroy(TextCache **cache);

void *text_cache_get(TextCache *cache, uint16_t font_id, StrSlice text);
ErrCode text_cache_put(TextCache *cache, uint16_t font_id, StrSlice text, void *value);
void text_cache_clear(TextCache *cache);

TextCacheStats text_cache_stats(const TextCache *cache);

#endif
