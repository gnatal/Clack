// Glyph atlas bookkeeping: hits, LRU eviction that never touches glyphs
// drawn in the current frame, and key validation.

#include <stdio.h>
#include <string.h>

#include "ui/atlas_cache.h"
#include "test_util.h"

static StrSlice key_n(char *buf, size_t cap, int n) {
    int len = snprintf(buf, cap, "glyph-%d", n);
    return str_make(buf, (size_t)len);
}

static void test_insert_and_lookup(void) {
    AtlasCache *cache = NULL;
    CHECK(atlas_cache_create(4, &cache) == ERR_OK);
    uint32_t cell = 99;
    bool evicted = true;
    CHECK(!atlas_cache_lookup(cache, str_from_cstr("a"), &cell));
    CHECK(atlas_cache_insert(cache, str_from_cstr("a"), &cell, &evicted) == ERR_OK);
    CHECK(cell == 0 && !evicted);
    CHECK(atlas_cache_insert(cache, str_from_cstr("ab"), &cell, &evicted) == ERR_OK);
    CHECK(cell == 1);
    uint32_t found = 99;
    CHECK(atlas_cache_lookup(cache, str_from_cstr("a"), &found) && found == 0);
    CHECK(atlas_cache_lookup(cache, str_from_cstr("ab"), &found) && found == 1);
    CHECK(!atlas_cache_lookup(cache, str_from_cstr("b"), &found));
    CHECK(atlas_cache_stats(cache).used == 2);
    atlas_cache_destroy(&cache);
    CHECK(cache == NULL);
}

static void test_lru_eviction_spares_current_frame(void) {
    AtlasCache *cache = NULL;
    CHECK(atlas_cache_create(3, &cache) == ERR_OK);
    char buf[32];
    uint32_t cell = 0;
    bool evicted = false;
    for (int i = 0; i < 3; i++) {
        atlas_cache_begin_frame(cache);
        CHECK(atlas_cache_insert(cache, key_n(buf, sizeof buf, i), &cell, &evicted) == ERR_OK);
    }
    // Frame: touch glyph 0, then add glyph 3 -> glyph 1 (oldest untouched) goes.
    atlas_cache_begin_frame(cache);
    CHECK(atlas_cache_lookup(cache, key_n(buf, sizeof buf, 0), &cell));
    CHECK(atlas_cache_insert(cache, key_n(buf, sizeof buf, 3), &cell, &evicted) == ERR_OK);
    CHECK(evicted && cell == 1);
    CHECK(!atlas_cache_lookup(cache, key_n(buf, sizeof buf, 1), &cell));
    CHECK(atlas_cache_lookup(cache, key_n(buf, sizeof buf, 2), &cell) && cell == 2);
    // Every cell now drawn this frame: inserting must fail, not evict.
    CHECK(atlas_cache_insert(cache, key_n(buf, sizeof buf, 4), &cell, &evicted) == ERR_LIMIT_REACHED);
    atlas_cache_begin_frame(cache);
    CHECK(atlas_cache_insert(cache, key_n(buf, sizeof buf, 4), &cell, &evicted) == ERR_OK);
    CHECK(atlas_cache_stats(cache).evictions == 2);
    atlas_cache_destroy(&cache);
}

static void test_many_keys_and_clear(void) {
    AtlasCache *cache = NULL;
    CHECK(atlas_cache_create(64, &cache) == ERR_OK);
    char buf[32];
    uint32_t cell = 0;
    bool evicted = false;
    for (int i = 0; i < 1000; i++) {
        atlas_cache_begin_frame(cache);
        StrSlice key = key_n(buf, sizeof buf, i);
        if (!atlas_cache_lookup(cache, key, &cell)) {
            CHECK(atlas_cache_insert(cache, key, &cell, &evicted) == ERR_OK);
        }
        CHECK(cell < 64);
        CHECK(atlas_cache_lookup(cache, key, &cell));
    }
    CHECK(atlas_cache_stats(cache).used == 64);
    atlas_cache_clear(cache);
    CHECK(atlas_cache_stats(cache).used == 0);
    CHECK(!atlas_cache_lookup(cache, key_n(buf, sizeof buf, 999), &cell));
    atlas_cache_destroy(&cache);
}

static void test_bad_keys(void) {
    AtlasCache *cache = NULL;
    CHECK(atlas_cache_create(0, &cache) == ERR_INVALID_ARG);
    CHECK(atlas_cache_create(2, &cache) == ERR_OK);
    char big[ATLAS_KEY_MAX_BYTES + 1];
    memset(big, 'x', sizeof big);
    uint32_t cell = 0;
    bool evicted = false;
    CHECK(atlas_cache_insert(cache, str_make(big, sizeof big), &cell, &evicted) == ERR_INVALID_ARG);
    CHECK(atlas_cache_insert(cache, str_make(big, 0), &cell, &evicted) == ERR_INVALID_ARG);
    CHECK(!atlas_cache_lookup(cache, str_make(big, sizeof big), &cell));
    atlas_cache_destroy(&cache);
}

int main(void) {
    RUN_TEST(test_insert_and_lookup);
    RUN_TEST(test_lru_eviction_spares_current_frame);
    RUN_TEST(test_many_keys_and_clear);
    RUN_TEST(test_bad_keys);
    return test_finish("atlas_cache");
}
