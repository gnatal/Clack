#include "ui/text_cache.h"

#include <SDL3/SDL_stdinc.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

_Static_assert((TEXT_CACHE_SETS & (TEXT_CACHE_SETS - 1u)) == 0, "set count must be a power of two");

typedef struct {
    bool is_used;
    uint16_t font_id;
    uint32_t hash;
    uint64_t last_used;  // Value of TextCache.tick at the latest hit/insert.
    void *value;
    size_t key_len;
    char key[TEXT_CACHE_MAX_KEY_BYTES];
} TextCacheEntry;

struct TextCache {
    TextCacheDestroyFn destroy;
    void *userdata;
    uint64_t tick;
    TextCacheStats stats;
    TextCacheEntry entries[TEXT_CACHE_CAPACITY];
};

// Non-cryptographic hash, used only to choose a set. A peer that crafts
// colliding strings can only cause cache misses, never wrong output, because
// every hit compares the full bytes.
static uint32_t text_cache_hash(uint16_t font_id, StrSlice text) {
    return SDL_murmur3_32(text.ptr, text.len, (Uint32)font_id);
}

static TextCacheEntry *text_cache_set(TextCache *cache, uint32_t hash) {
    size_t set = hash & (TEXT_CACHE_SETS - 1u);
    return &cache->entries[set * TEXT_CACHE_WAYS];
}

static bool text_cache_entry_matches(const TextCacheEntry *entry, uint16_t font_id, uint32_t hash,
                                     StrSlice text) {
    return entry->is_used && entry->hash == hash && entry->font_id == font_id &&
           entry->key_len == text.len && memcmp(entry->key, text.ptr, text.len) == 0;
}

static void text_cache_release(TextCache *cache, TextCacheEntry *entry) {
    if (!entry->is_used) {
        return;
    }
    cache->destroy(entry->value, cache->userdata);
    entry->value = NULL;
    entry->is_used = false;
    cache->stats.count--;
}

ErrCode text_cache_create(TextCacheDestroyFn destroy, void *userdata, TextCache **out_cache) {
    if (destroy == NULL || out_cache == NULL) {
        return ERR_INVALID_ARG;
    }
    TextCache *cache = calloc(1, sizeof(*cache));
    if (cache == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    cache->destroy = destroy;
    cache->userdata = userdata;
    *out_cache = cache;
    return ERR_OK;
}

void text_cache_clear(TextCache *cache) {
    if (cache == NULL) {
        return;
    }
    for (size_t i = 0; i < TEXT_CACHE_CAPACITY; i++) {
        text_cache_release(cache, &cache->entries[i]);
    }
}

void text_cache_destroy(TextCache **cache) {
    if (cache == NULL || *cache == NULL) {
        return;
    }
    text_cache_clear(*cache);
    free(*cache);
    *cache = NULL;
}

void *text_cache_get(TextCache *cache, uint16_t font_id, StrSlice text) {
    if (cache == NULL || text.len == 0 || text.len > TEXT_CACHE_MAX_KEY_BYTES) {
        return NULL;
    }
    uint32_t hash = text_cache_hash(font_id, text);
    TextCacheEntry *set = text_cache_set(cache, hash);
    for (size_t way = 0; way < TEXT_CACHE_WAYS; way++) {
        if (text_cache_entry_matches(&set[way], font_id, hash, text)) {
            set[way].last_used = ++cache->tick;
            cache->stats.hits++;
            return set[way].value;
        }
    }
    cache->stats.misses++;
    return NULL;
}

// Picks the slot already holding this key (so a duplicate put replaces it),
// else a free slot, else the least recently used one.
static TextCacheEntry *text_cache_victim(TextCacheEntry *set, uint16_t font_id, uint32_t hash,
                                         StrSlice text) {
    for (size_t way = 0; way < TEXT_CACHE_WAYS; way++) {
        if (text_cache_entry_matches(&set[way], font_id, hash, text)) {
            return &set[way];
        }
    }
    TextCacheEntry *victim = &set[0];
    for (size_t way = 0; way < TEXT_CACHE_WAYS; way++) {
        if (!set[way].is_used) {
            return &set[way];
        }
        if (set[way].last_used < victim->last_used) {
            victim = &set[way];
        }
    }
    return victim;
}

ErrCode text_cache_put(TextCache *cache, uint16_t font_id, StrSlice text, void *value) {
    if (cache == NULL || value == NULL || text.len == 0 || text.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    if (text.len > TEXT_CACHE_MAX_KEY_BYTES) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint32_t hash = text_cache_hash(font_id, text);
    TextCacheEntry *set = text_cache_set(cache, hash);
    TextCacheEntry *slot = text_cache_victim(set, font_id, hash, text);
    if (slot->value == value && text_cache_entry_matches(slot, font_id, hash, text)) {
        slot->last_used = ++cache->tick;  // Same object re-stored: nothing to release.
        return ERR_OK;
    }
    if (slot->is_used) {
        bool is_replacement = text_cache_entry_matches(slot, font_id, hash, text);
        text_cache_release(cache, slot);
        if (!is_replacement) {
            cache->stats.evictions++;
        }
    }
    slot->is_used = true;
    slot->font_id = font_id;
    slot->hash = hash;
    slot->last_used = ++cache->tick;
    slot->value = value;
    slot->key_len = text.len;
    memcpy(slot->key, text.ptr, text.len);
    cache->stats.count++;
    return ERR_OK;
}

TextCacheStats text_cache_stats(const TextCache *cache) {
    TextCacheStats empty = {0};
    return (cache == NULL) ? empty : cache->stats;
}
