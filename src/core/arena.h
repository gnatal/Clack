#ifndef CLACK_CORE_ARENA_H
#define CLACK_CORE_ARENA_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

typedef struct {
    uint8_t *base;
    size_t capacity;
    size_t max_capacity;
    size_t used;
    size_t peak;
} Arena;

typedef struct {
    uint32_t offset;
    uint32_t len;
} ArenaSlice;

#define ARENA_SLICE_INVALID ((ArenaSlice){UINT32_MAX, 0u})

static inline bool arena_slice_is_valid(ArenaSlice slice) {
    return slice.offset != UINT32_MAX;
}

ErrCode arena_init(Arena *arena, size_t capacity);
ErrCode arena_init_growable(Arena *arena, size_t initial_capacity, size_t max_capacity);
void arena_destroy(Arena *arena);

void *arena_alloc(Arena *arena, size_t size, size_t align);
void *arena_alloc_array(Arena *arena, size_t count, size_t elem_size, size_t align);
StrSlice arena_copy_str(Arena *arena, StrSlice text);

ArenaSlice arena_push_str(Arena *arena, StrSlice text);
StrSlice arena_slice_str(const Arena *arena, ArenaSlice slice);

void arena_reset(Arena *arena);

#endif
