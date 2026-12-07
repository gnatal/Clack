#ifndef CLACK_UI_ATLAS_CACHE_H
#define CLACK_UI_ATLAS_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Bookkeeping for the color-emoji glyph atlas (Part 4): which emoji cluster
// lives in which fixed-size cell of the atlas textures.
//
// Pure logic (no SDL), unit-tested in tests/unit/test_atlas_cache.c. The
// renderer owns the textures and maps a cell index to a page and position.
//
// Keys are the cluster's exact bytes (compared in full, so hash collisions
// are harmless). A miss takes a free cell, else the least recently used cell
// not drawn in the current frame; when every cell is in use this frame the
// insert fails and the caller draws a fallback instead of thrashing.

// One cluster is at most UNICODE_MAX_CLUSTER_CODEPOINTS (16) code points of
// up to 4 bytes after sanitizing.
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

// Starts a frame: cells used from now on are protected from eviction.
void atlas_cache_begin_frame(AtlasCache *cache);
// Cell holding `key`, marked as used this frame; false on a miss.
bool atlas_cache_lookup(AtlasCache *cache, StrSlice key, uint32_t *out_cell);
// Claims a cell for a key that is not cached (the caller then rasterizes
// into it). *out_evicted tells whether the cell held another glyph.
// ERR_LIMIT_REACHED when every cell is in use this frame; ERR_INVALID_ARG
// for an empty or over-long key.
ErrCode atlas_cache_insert(AtlasCache *cache, StrSlice key, uint32_t *out_cell, bool *out_evicted);
// Forgets every glyph (e.g. after a pixel-density change).
void atlas_cache_clear(AtlasCache *cache);

AtlasCacheStats atlas_cache_stats(const AtlasCache *cache);

#endif
