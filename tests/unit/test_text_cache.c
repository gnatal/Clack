#include <SDL3/SDL_stdinc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_util.h"
#include "ui/text_cache.h"

// Values are heap ints; the destroy callback frees them and counts calls, so
// every test can prove each value is released exactly once (ASan catches
// double frees, the counters catch leaks).
typedef struct {
    int destroyed;
} DestroyLog;

static void destroy_value(void *value, void *userdata) {
    DestroyLog *log = userdata;
    log->destroyed++;
    free(value);
}

static int *make_value(int v) {
    int *p = malloc(sizeof(*p));
    *p = v;
    return p;
}

static StrSlice key_text(char *buf, size_t cap, int i) {
    int n = snprintf(buf, cap, "line number %d", i);
    return str_make(buf, (size_t)n);
}

// Same set selection as the cache uses (murmur3 seeded with the font id).
static size_t set_of(uint16_t font_id, StrSlice text) {
    return SDL_murmur3_32(text.ptr, text.len, font_id) & (TEXT_CACHE_SETS - 1u);
}

static void test_miss_then_hit(void) {
    DestroyLog log = {0};
    TextCache *cache = NULL;
    CHECK(text_cache_create(destroy_value, &log, &cache) == ERR_OK);
    StrSlice key = str_from_cstr("hello");
    CHECK(text_cache_get(cache, 0, key) == NULL);
    int *value = make_value(7);
    CHECK(text_cache_put(cache, 0, key, value) == ERR_OK);
    CHECK(text_cache_get(cache, 0, key) == value);
    // Same bytes with a different font are a different entry.
    CHECK(text_cache_get(cache, 1, key) == NULL);
    // A copy of the key in other memory must still hit (keys are stored inline).
    char copy[8] = "hello";
    CHECK(text_cache_get(cache, 0, str_make(copy, 5)) == value);
    TextCacheStats stats = text_cache_stats(cache);
    CHECK(stats.hits == 2 && stats.misses == 2 && stats.count == 1);
    text_cache_destroy(&cache);
    CHECK(cache == NULL && log.destroyed == 1);
}

static void test_rejects_bad_keys(void) {
    DestroyLog log = {0};
    TextCache *cache = NULL;
    CHECK(text_cache_create(destroy_value, &log, &cache) == ERR_OK);
    static char big[TEXT_CACHE_MAX_KEY_BYTES + 1];
    memset(big, 'x', sizeof(big));
    int *value = make_value(1);
    CHECK(text_cache_put(cache, 0, str_make(big, sizeof(big)), value) == ERR_BUFFER_TOO_SMALL);
    CHECK(text_cache_put(cache, 0, str_make("", 0), value) == ERR_INVALID_ARG);
    CHECK(text_cache_get(cache, 0, str_make(big, sizeof(big))) == NULL);
    CHECK(log.destroyed == 0);  // Rejected puts leave ownership with the caller.
    free(value);
    // Exactly the maximum length is cacheable.
    CHECK(text_cache_put(cache, 0, str_make(big, TEXT_CACHE_MAX_KEY_BYTES), make_value(2)) == ERR_OK);
    CHECK(text_cache_create(NULL, NULL, &cache) == ERR_INVALID_ARG);
    text_cache_destroy(&cache);
    CHECK(log.destroyed == 1);
}

// Finds `count` distinct keys that all map to the same set as key 0.
static size_t colliding_keys(char bufs[][32], StrSlice *out, size_t count) {
    size_t found = 0;
    size_t target = 0;
    for (int i = 0; i < 100000 && found < count; i++) {
        StrSlice k = key_text(bufs[found], sizeof(bufs[0]), i);
        if (found == 0) {
            target = set_of(0, k);
        }
        if (set_of(0, k) == target) {
            out[found++] = k;
        }
    }
    return found;
}

static void test_collisions_and_lru_eviction(void) {
    DestroyLog log = {0};
    TextCache *cache = NULL;
    CHECK(text_cache_create(destroy_value, &log, &cache) == ERR_OK);
    enum { N = TEXT_CACHE_WAYS + 1 };
    char bufs[N][32];
    StrSlice keys[N];
    CHECK(colliding_keys(bufs, keys, N) == N);

    int *values[N];
    for (size_t i = 0; i < TEXT_CACHE_WAYS; i++) {
        values[i] = make_value((int)i);
        CHECK(text_cache_put(cache, 0, keys[i], values[i]) == ERR_OK);
    }
    // All colliding keys coexist and resolve to their own values.
    for (size_t i = 0; i < TEXT_CACHE_WAYS; i++) {
        CHECK(text_cache_get(cache, 0, keys[i]) == values[i]);
    }
    // Touch key 0 so key 1 becomes the least recently used.
    CHECK(text_cache_get(cache, 0, keys[0]) == values[0]);
    values[N - 1] = make_value(99);
    CHECK(text_cache_put(cache, 0, keys[N - 1], values[N - 1]) == ERR_OK);
    CHECK(log.destroyed == 1);
    CHECK(text_cache_get(cache, 0, keys[1]) == NULL);            // Evicted.
    CHECK(text_cache_get(cache, 0, keys[0]) == values[0]);       // Survived.
    CHECK(text_cache_get(cache, 0, keys[N - 1]) == values[N - 1]);
    TextCacheStats stats = text_cache_stats(cache);
    CHECK(stats.evictions == 1 && stats.count == TEXT_CACHE_WAYS);
    text_cache_destroy(&cache);
    CHECK(log.destroyed == N);
}

static void test_replace_existing_key(void) {
    DestroyLog log = {0};
    TextCache *cache = NULL;
    CHECK(text_cache_create(destroy_value, &log, &cache) == ERR_OK);
    StrSlice key = str_from_cstr("same key");
    int *first = make_value(1);
    int *second = make_value(2);
    CHECK(text_cache_put(cache, 0, key, first) == ERR_OK);
    CHECK(text_cache_put(cache, 0, key, first) == ERR_OK);   // Same object: kept.
    CHECK(log.destroyed == 0);
    CHECK(text_cache_put(cache, 0, key, second) == ERR_OK);  // New object: old one released.
    CHECK(log.destroyed == 1);
    CHECK(text_cache_get(cache, 0, key) == second);
    CHECK(text_cache_stats(cache).count == 1 && text_cache_stats(cache).evictions == 0);
    text_cache_destroy(&cache);
    CHECK(log.destroyed == 2);
}

static void test_capacity_is_bounded_and_clear_releases_all(void) {
    DestroyLog log = {0};
    TextCache *cache = NULL;
    CHECK(text_cache_create(destroy_value, &log, &cache) == ERR_OK);
    const int inserted = 5000;  // Far more than capacity (a long chat session).
    char buf[32];
    for (int i = 0; i < inserted; i++) {
        CHECK(text_cache_put(cache, 0, key_text(buf, sizeof(buf), i), make_value(i)) == ERR_OK);
    }
    TextCacheStats stats = text_cache_stats(cache);
    CHECK(stats.count <= TEXT_CACHE_CAPACITY);
    CHECK((int)stats.count + log.destroyed == inserted);  // Nothing leaked or lost.
    text_cache_clear(cache);
    CHECK(text_cache_stats(cache).count == 0 && log.destroyed == inserted);
    // Usable after clear.
    CHECK(text_cache_put(cache, 0, str_from_cstr("again"), make_value(1)) == ERR_OK);
    text_cache_destroy(&cache);
    CHECK(log.destroyed == inserted + 1);
    text_cache_destroy(&cache);  // Second destroy is a no-op.
}

int main(void) {
    RUN_TEST(test_miss_then_hit);
    RUN_TEST(test_rejects_bad_keys);
    RUN_TEST(test_collisions_and_lru_eviction);
    RUN_TEST(test_replace_existing_key);
    RUN_TEST(test_capacity_is_bounded_and_clear_releases_all);
    return test_finish("text_cache");
}
