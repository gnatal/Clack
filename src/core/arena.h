#ifndef CLACK_CORE_ARENA_H
#define CLACK_CORE_ARENA_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Linear (bump) allocator backed by one fixed heap block.
//
// Invariants:
//   * Memory is reserved once in arena_init; allocations never grow the block,
//     so pointers stay valid until arena_reset/arena_destroy.
//   * Allocation failure returns NULL (never aborts); callers must check.
//   * Every allocation is zero-filled.
typedef struct {
    uint8_t *base;
    size_t capacity;
    size_t used;
    size_t peak;  // High-water mark, useful for sizing tiers.
} Arena;

ErrCode arena_init(Arena *arena, size_t capacity);
void arena_destroy(Arena *arena);

// align must be a power of two. Returns NULL when the arena is exhausted.
void *arena_alloc(Arena *arena, size_t size, size_t align);
// Overflow-checked count * elem_size allocation.
void *arena_alloc_array(Arena *arena, size_t count, size_t elem_size, size_t align);
// Copies text into the arena and NUL-terminates the copy (handy for C APIs).
// Returns an empty slice with ptr == NULL on exhaustion.
StrSlice arena_copy_str(Arena *arena, StrSlice text);

// Invalidates every allocation; the backing block is kept for reuse.
void arena_reset(Arena *arena);

#endif
