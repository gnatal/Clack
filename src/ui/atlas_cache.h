#ifndef CLACK_UI_ATLAS_CACHE_H
#define CLACK_UI_ATLAS_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define ATLAS_KEY_MAX_BYTES 64u

typedef struct AtlasCache AtlasCache;

typedef struct {
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    uint32_t used;
} AtlasCacheStats;

ErrCode atlas_cache_create(uint32_t cell_count, AtlasCache **out_cache);
void atlas_cache_destroy(AtlasCache **cache);

void atlas_cache_begin_frame(AtlasCache *cache);
bool atlas_cache_lookup(AtlasCache *cache, StrSlice key, uint32_t *out_cell);
ErrCode atlas_cache_insert(AtlasCache *cache, StrSlice key, uint32_t *out_cell, bool *out_evicted);
void atlas_cache_clear(AtlasCache *cache);

AtlasCacheStats atlas_cache_stats(const AtlasCache *cache);

#endif
