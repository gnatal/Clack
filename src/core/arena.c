#include "core/arena.h"

#include <stdlib.h>
#include <string.h>

ErrCode arena_init(Arena *arena, size_t capacity) {
    if (arena == NULL || capacity == 0) {
        return ERR_INVALID_ARG;
    }
    Arena fresh = {0};
    fresh.base = calloc(1, capacity);
    if (fresh.base == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    fresh.capacity = capacity;
    *arena = fresh;
    return ERR_OK;
}

void arena_destroy(Arena *arena) {
    if (arena == NULL) {
        return;
    }
    free(arena->base);
    arena->base = NULL;
    arena->capacity = 0;
    arena->used = 0;
    arena->peak = 0;
}

static bool arena_is_power_of_two(size_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

void *arena_alloc(Arena *arena, size_t size, size_t align) {
    if (arena == NULL || arena->base == NULL || !arena_is_power_of_two(align)) {
        return NULL;
    }
    // Align the absolute address, not just the offset, so the result is
    // correct regardless of the base pointer's own alignment.
    uintptr_t base_addr = (uintptr_t)arena->base;
    uintptr_t current = base_addr + arena->used;
    uintptr_t aligned = (current + (align - 1)) & ~((uintptr_t)align - 1);
    size_t padding = (size_t)(aligned - current);

    size_t remaining = arena->capacity - arena->used;
    if (padding > remaining || size > remaining - padding) {
        return NULL;
    }
    size_t offset = arena->used + padding;
    void *result = &arena->base[offset];
    // Bytes at or above the high-water mark were never handed out, so they
    // are still zero from calloc. Only re-zero memory a previous use (before
    // an arena_reset) may have dirtied; untouched pages stay uncommitted.
    if (offset < arena->peak) {
        size_t dirty = arena->peak - offset;
        memset(result, 0, (size < dirty) ? size : dirty);
    }
    arena->used = offset + size;
    if (arena->used > arena->peak) {
        arena->peak = arena->used;
    }
    return result;
}

void *arena_alloc_array(Arena *arena, size_t count, size_t elem_size, size_t align) {
    if (elem_size != 0 && count > SIZE_MAX / elem_size) {
        return NULL;
    }
    return arena_alloc(arena, count * elem_size, align);
}

StrSlice arena_copy_str(Arena *arena, StrSlice text) {
    StrSlice empty = {0};
    if (text.len == SIZE_MAX) {
        return empty;
    }
    char *copy = arena_alloc(arena, text.len + 1, 1);
    if (copy == NULL) {
        return empty;
    }
    if (text.len > 0) {
        memcpy(copy, text.ptr, text.len);
    }
    copy[text.len] = '\0';
    return str_make(copy, text.len);
}

void arena_reset(Arena *arena) {
    if (arena == NULL) {
        return;
    }
    arena->used = 0;
}
