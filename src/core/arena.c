#include "core/arena.h"

#include <stdlib.h>
#include <string.h>

ErrCode arena_init_growable(Arena *arena, size_t initial_capacity, size_t max_capacity) {
    if (arena == NULL || initial_capacity == 0 || max_capacity < initial_capacity) {
        return ERR_INVALID_ARG;
    }
    Arena fresh = {0};
    fresh.base = calloc(1, initial_capacity);
    if (fresh.base == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    fresh.capacity = initial_capacity;
    fresh.max_capacity = max_capacity;
    *arena = fresh;
    return ERR_OK;
}

ErrCode arena_init(Arena *arena, size_t capacity) {
    return arena_init_growable(arena, capacity, capacity);
}

void arena_destroy(Arena *arena) {
    if (arena == NULL) {
        return;
    }
    free(arena->base);
    arena->base = NULL;
    arena->capacity = 0;
    arena->max_capacity = 0;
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

static bool arena_grow(Arena *arena, size_t needed_total) {
    if (needed_total <= arena->capacity) {
        return true;
    }
    if (needed_total > arena->max_capacity) {
        return false;
    }
    size_t next = arena->capacity;
    while (next < needed_total) {
        if (next > arena->max_capacity / 2u) {
            next = arena->max_capacity;
            break;
        }
        next *= 2u;
    }
    uint8_t *grown = realloc(arena->base, next);
    if (grown == NULL) {
        return false;
    }
    // Zero only if bytes below peak could be read, though peak <= old capacity.
    arena->base = grown;
    arena->capacity = next;
    return true;
}

ArenaSlice arena_push_str(Arena *arena, StrSlice text) {
    if (arena == NULL || arena->base == NULL || (text.ptr == NULL && text.len > 0)) {
        return ARENA_SLICE_INVALID;
    }
    if (text.len > (size_t)UINT32_MAX - 1u) {
        return ARENA_SLICE_INVALID;
    }
    size_t need = text.len + 1u;
    if (need > SIZE_MAX - arena->used) {
        return ARENA_SLICE_INVALID;
    }
    size_t next_used = arena->used + need;
    if (next_used > (size_t)UINT32_MAX || !arena_grow(arena, next_used)) {
        return ARENA_SLICE_INVALID;
    }
    uint32_t offset = (uint32_t)arena->used;
    char *dst = (char *)&arena->base[offset];
    if (text.len > 0) {
        memcpy(dst, text.ptr, text.len);
    }
    dst[text.len] = '\0';
    arena->used = next_used;
    if (arena->used > arena->peak) {
        arena->peak = arena->used;
    }
    return (ArenaSlice){.offset = offset, .len = (uint32_t)text.len};
}

StrSlice arena_slice_str(const Arena *arena, ArenaSlice slice) {
    if (arena == NULL || arena->base == NULL || !arena_slice_is_valid(slice)) {
        return str_make("", 0);
    }
    if ((size_t)slice.offset > arena->used || (size_t)slice.len > arena->used - (size_t)slice.offset) {
        return str_make("", 0);
    }
    return str_make((const char *)&arena->base[slice.offset], slice.len);
}

void arena_reset(Arena *arena) {
    if (arena == NULL) {
        return;
    }
    arena->used = 0;
}
