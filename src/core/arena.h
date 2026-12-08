#ifndef CLACK_CORE_ARENA_H
#define CLACK_CORE_ARENA_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Linear (bump) allocator backed by one contiguous heap block.
//
// Invariants:
//   * Fixed arenas (arena_init) never reallocate, so raw pointers from
//     arena_alloc stay valid until arena_reset/arena_destroy.
//   * Growable arenas (arena_init_growable) start small and double up to
//     max_capacity on demand; callers reference their contents via ArenaSlice
//     (offset + len) instead of raw pointers so growth never invalidates refs.
//   * Allocation failure returns NULL / ARENA_SLICE_INVALID (never aborts).
//   * Every allocation is zero-filled.
typedef struct {
    uint8_t *base;
    size_t capacity;
    size_t max_capacity;
    size_t used;
    size_t peak;  // High-water mark, useful for sizing tiers.
} Arena;

// Offset-based string/byte slice into a contiguous Arena block (Part 7).
// Survives growable arena reallocations and takes 8 bytes (half of StrSlice).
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

// align must be a power of two. Returns NULL when the arena is exhausted.
void *arena_alloc(Arena *arena, size_t size, size_t align);
// Overflow-checked count * elem_size allocation.
void *arena_alloc_array(Arena *arena, size_t count, size_t elem_size, size_t align);
// Copies text into a fixed arena and NUL-terminates the copy (handy for C APIs).
// Returns an empty slice with ptr == NULL on exhaustion.
StrSlice arena_copy_str(Arena *arena, StrSlice text);

// Copies text (+ NUL terminator) into the arena, growing if growable.
// Returns ARENA_SLICE_INVALID on exhaustion or if text exceeds UINT32_MAX.
ArenaSlice arena_push_str(Arena *arena, StrSlice text);
// Resolves an ArenaSlice back into a bounds-checked StrSlice.
StrSlice arena_slice_str(const Arena *arena, ArenaSlice slice);

// Invalidates every allocation; the backing block is kept for reuse.
void arena_reset(Arena *arena);

#endif
