# `src/ui/model/layout/` Notes

Caches and list maths used while laying out a frame.

## `atlas_cache.c`
- `uint32_t next;` — Next cell in the same hash bucket.
- `uint32_t *buckets;` — Head cell per bucket.
- `uint32_t bucket_count;` — Power of two.
- `uint32_t next_free;` — Cells below this have been handed out at least once.
- `static uint32_t atlas_hash(StrSlice key) {` — FNV-1a: fast and plenty for short keys we compare in full anyway.
- `static uint32_t atlas_pick_victim(const AtlasCache *cache) {` — Least recently used cell not drawn this frame, or ATLAS_NO_CELL.

## `atlas_cache.h`
- `#define ATLAS_KEY_MAX_BYTES 64u` — Bookkeeping for the color-emoji glyph atlas (Part 4): which emoji cluster lives in which fixed-size cell of the atlas textures.
- `#define ATLAS_KEY_MAX_BYTES 64u` — Pure logic (no SDL), unit-tested in tests/unit/test_atlas_cache.c. The renderer owns the textures and maps a cell index to a page and position.
- `#define ATLAS_KEY_MAX_BYTES 64u` — Keys are the cluster's exact bytes (compared in full, so hash collisions are harmless). A miss takes a free cell, else the least recently used cell not drawn in the current frame; when every cell is in use this frame the insert fails and the caller draws a fallback instead of thrashing.
- `#define ATLAS_KEY_MAX_BYTES 64u` — One cluster is at most UNICODE_MAX_CLUSTER_CODEPOINTS (16) code points of up to 4 bytes after sanitizing.
- `void atlas_cache_begin_frame(AtlasCache *cache);` — Starts a frame: cells used from now on are protected from eviction.
- `bool atlas_cache_lookup(AtlasCache *cache, StrSlice key, uint32_t *out_cell);` — Cell holding `key`, marked as used this frame; false on a miss.
- `ErrCode atlas_cache_insert(AtlasCache *cache, StrSlice key, uint32_t *out_cell, bool *out_evi...` — Claims a cell for a key that is not cached (the caller then rasterizes into it). *out_evicted tells whether the cell held another glyph. ERR_LIMIT_REACHED when every cell is in use this frame; ERR_INVALID_ARG for an empty or over-long key.
- `void atlas_cache_clear(AtlasCache *cache);` — Forgets every glyph (e.g. after a pixel-density change).

## `text_cache.c`
- `uint64_t last_used;` — Value of TextCache.tick at the latest hit/insert.
- `static uint32_t text_cache_hash(uint16_t font_id, StrSlice text) {` — Non-cryptographic hash, used only to choose a set. A peer that crafts colliding strings can only cause cache misses, never wrong output, because every hit compares the full bytes.
- `static TextCacheEntry *text_cache_victim(TextCacheEntry *set, uint16_t font_id, uint32_t hash,` — Picks the slot already holding this key (so a duplicate put replaces it), else a free slot, else the least recently used one.
- `slot->last_used = ++cache->tick;` — Same object re-stored: nothing to release.

## `text_cache.h`
- `#define TEXT_CACHE_SETS          64u` — Bounded cache of shaped text objects, keyed by (font id, exact bytes).
- `#define TEXT_CACHE_SETS          64u` — Why: SDL_ttf keeps glyph bitmaps in its atlas across frames, but creating a TTF_Text re-runs shaping (HarfBuzz) and rebuilds draw sequences, with several mallocs per string, every frame. Caching the TTF_Text skips all of that for unchanged strings.
- `#define TEXT_CACHE_SETS          64u` — Layout: set-associative, TEXT_CACHE_SETS x TEXT_CACHE_WAYS slots with keys stored inline. One allocation at creation and none afterwards. Each lookup probes one set (4 slots) and compares full bytes, so hash collisions are harmless. A full set evicts its least recently used slot.
- `#define TEXT_CACHE_SETS          64u` — Values are opaque (void *) and released through the destroy callback, which keeps this module free of SDL_ttf and unit-testable.
- `#define TEXT_CACHE_MAX_KEY_BYTES 512u` — Longer strings are not cached (callers draw them uncached). One wrapped chat line is well below this.
- `void text_cache_destroy(TextCache **cache);` — Releases every cached value through the destroy callback, then frees.
- `void *text_cache_get(TextCache *cache, uint16_t font_id, StrSlice text);` — Returns the cached value or NULL. A hit marks the entry most recently used.
- `ErrCode text_cache_put(TextCache *cache, uint16_t font_id, StrSlice text, void *value);` — Stores a value for a key that is not cached yet. On ERR_OK the cache owns `value`. On failure (key too long or empty) the caller still owns it.
- `void text_cache_clear(TextCache *cache);` — Releases every value (e.g. when fonts are resized).

## `virtual_list.c`
- `float virtual_list_offset_of(const float *heights, size_t count, size_t index) {` — The window holds at most ~1000 rows, so linear prefix sums each frame cost microseconds; no index structure is needed.
- `while (i < count && top + heights[i] <= view_top) {` — Skip rows that end above the visible band.
- `while (i < count && top < view_bottom) {` — Take rows that start inside the visible band.

## `virtual_list.h`
- `typedef struct {` — Virtualized scrolling math for a vertical list of variable-height rows. Pure functions over an array of row heights, unit tested.
- `typedef struct {` — Only rows in [first, end) are laid out; spacers of top_pad and bottom_pad stand in for everything else, so the scroll container keeps the full content height while layout cost depends only on the viewport.
- `size_t first;` — First row to lay out.
- `size_t end;` — One past the last row to lay out.
- `float top_pad;` — Height of rows [0, first).
- `float bottom_pad;` — Height of rows [end, count).
- `float total;` — Height of all rows.
- `VirtualRange virtual_list_range(const float *heights, size_t count, float scroll, float viewp...` — scroll: distance from the content top to the viewport top (>= 0). overscan: extra pixels laid out above and below to hide pop-in.
- `float virtual_list_offset_of(const float *heights, size_t count, size_t index);` — Top offset of row `index` (index == count gives the total height).
- `size_t virtual_list_index_at(const float *heights, size_t count, float offset, float *out_row...` — Row containing content offset `offset` (clamped), and that row's top.
