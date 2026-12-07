#include "ui/atlas_cache.h"

#include <stdlib.h>
#include <string.h>

#define ATLAS_NO_CELL UINT32_MAX

typedef struct {
    bool is_used;
    uint8_t len;
    char bytes[ATLAS_KEY_MAX_BYTES];
    uint32_t next;       // Next cell in the same hash bucket.
    uint32_t bucket;
    uint64_t last_frame;
} AtlasCell;

struct AtlasCache {
    AtlasCell *cells;
    uint32_t cell_count;
    uint32_t *buckets;   // Head cell per bucket.
    uint32_t bucket_count;  // Power of two.
    uint64_t frame;
    uint32_t used;
    uint32_t next_free;  // Cells below this have been handed out at least once.
    AtlasCacheStats stats;
};

// FNV-1a: fast and plenty for short keys we compare in full anyway.
static uint32_t atlas_hash(StrSlice key) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < key.len; i++) {
        h ^= (uint8_t)key.ptr[i];
        h *= 16777619u;
    }
    return h;
}

ErrCode atlas_cache_create(uint32_t cell_count, AtlasCache **out_cache) {
    if (out_cache == NULL || cell_count == 0 || cell_count > (1u << 20)) {
        return ERR_INVALID_ARG;
    }
    AtlasCache *cache = calloc(1, sizeof(*cache));
    if (cache == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    uint32_t buckets = 1;
    while (buckets < cell_count * 2u) {
        buckets *= 2u;
    }
    cache->cells = calloc(cell_count, sizeof(AtlasCell));
    cache->buckets = malloc((size_t)buckets * sizeof(uint32_t));
    if (cache->cells == NULL || cache->buckets == NULL) {
        atlas_cache_destroy(&cache);
        return ERR_OUT_OF_MEMORY;
    }
    cache->cell_count = cell_count;
    cache->bucket_count = buckets;
    cache->frame = 1;
    atlas_cache_clear(cache);
    *out_cache = cache;
    return ERR_OK;
}

void atlas_cache_destroy(AtlasCache **cache) {
    if (cache == NULL || *cache == NULL) {
        return;
    }
    free((*cache)->cells);
    (*cache)->cells = NULL;
    free((*cache)->buckets);
    (*cache)->buckets = NULL;
    free(*cache);
    *cache = NULL;
}

void atlas_cache_clear(AtlasCache *cache) {
    for (uint32_t i = 0; i < cache->bucket_count; i++) {
        cache->buckets[i] = ATLAS_NO_CELL;
    }
    memset(cache->cells, 0, (size_t)cache->cell_count * sizeof(AtlasCell));
    cache->used = 0;
    cache->next_free = 0;
    cache->stats.used = 0;
}

void atlas_cache_begin_frame(AtlasCache *cache) {
    cache->frame++;
}

static bool atlas_cell_matches(const AtlasCell *cell, StrSlice key) {
    return cell->len == key.len && memcmp(cell->bytes, key.ptr, key.len) == 0;
}

bool atlas_cache_lookup(AtlasCache *cache, StrSlice key, uint32_t *out_cell) {
    if (key.len == 0 || key.len > ATLAS_KEY_MAX_BYTES) {
        return false;
    }
    uint32_t bucket = atlas_hash(key) & (cache->bucket_count - 1u);
    for (uint32_t i = cache->buckets[bucket]; i != ATLAS_NO_CELL; i = cache->cells[i].next) {
        if (atlas_cell_matches(&cache->cells[i], key)) {
            cache->cells[i].last_frame = cache->frame;
            cache->stats.hits++;
            *out_cell = i;
            return true;
        }
    }
    cache->stats.misses++;
    return false;
}

static void atlas_unlink(AtlasCache *cache, uint32_t index) {
    AtlasCell *cell = &cache->cells[index];
    uint32_t *link = &cache->buckets[cell->bucket];
    while (*link != ATLAS_NO_CELL && *link != index) {
        link = &cache->cells[*link].next;
    }
    if (*link == index) {
        *link = cell->next;
    }
    cell->is_used = false;
    cache->used--;
}

// Least recently used cell not drawn this frame, or ATLAS_NO_CELL.
static uint32_t atlas_pick_victim(const AtlasCache *cache) {
    uint32_t victim = ATLAS_NO_CELL;
    uint64_t oldest = UINT64_MAX;
    for (uint32_t i = 0; i < cache->cell_count; i++) {
        const AtlasCell *cell = &cache->cells[i];
        if (cell->last_frame < cache->frame && cell->last_frame < oldest) {
            oldest = cell->last_frame;
            victim = i;
        }
    }
    return victim;
}

static uint32_t atlas_take_cell(AtlasCache *cache, bool *out_evicted) {
    *out_evicted = false;
    if (cache->next_free < cache->cell_count) {
        return cache->next_free++;
    }
    uint32_t victim = atlas_pick_victim(cache);
    if (victim != ATLAS_NO_CELL && cache->cells[victim].is_used) {
        atlas_unlink(cache, victim);
        cache->stats.evictions++;
        *out_evicted = true;
    }
    return victim;
}

ErrCode atlas_cache_insert(AtlasCache *cache, StrSlice key, uint32_t *out_cell, bool *out_evicted) {
    if (cache == NULL || out_cell == NULL || out_evicted == NULL || key.len == 0 ||
        key.len > ATLAS_KEY_MAX_BYTES) {
        return ERR_INVALID_ARG;
    }
    uint32_t index = atlas_take_cell(cache, out_evicted);
    if (index == ATLAS_NO_CELL) {
        return ERR_LIMIT_REACHED;
    }
    AtlasCell *cell = &cache->cells[index];
    cell->is_used = true;
    cell->len = (uint8_t)key.len;
    memcpy(cell->bytes, key.ptr, key.len);
    cell->last_frame = cache->frame;
    cell->bucket = atlas_hash(key) & (cache->bucket_count - 1u);
    cell->next = cache->buckets[cell->bucket];
    cache->buckets[cell->bucket] = index;
    cache->used++;
    cache->stats.used = cache->used;
    *out_cell = index;
    return ERR_OK;
}

AtlasCacheStats atlas_cache_stats(const AtlasCache *cache) {
    AtlasCacheStats stats = cache->stats;
    stats.used = cache->used;
    return stats;
}
