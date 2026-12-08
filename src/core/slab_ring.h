#ifndef CLACK_CORE_SLAB_RING_H
#define CLACK_CORE_SLAB_RING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Thread-safe circular text slab backed by one contiguous arena block (Part 7).
//
// Eliminates per-message malloc()/free() across producer/consumer queues
// (Transport <-> UI, UI <-> Store). Strings are appended tightly in FIFO
// order with an 8-byte header; out-of-order frees are marked and reclaimed
// automatically as the tail advances.
//
// Invariants:
//   * Single contiguous allocation at creation; zero heap allocations during
//     push/release.
//   * Every stored string is NUL-terminated and returned with its ArenaSlice
//     offset so release takes O(1).

#define SLAB_RING_INVALID_OFFSET UINT32_MAX

typedef struct SlabRing SlabRing;

ErrCode slab_ring_create(size_t capacity_bytes, SlabRing **out_ring);
void slab_ring_destroy(SlabRing **ring);

// Copies `text` (+ NUL) into the slab. Returns ERR_QUEUE_FULL if not enough
// contiguous space is currently free. Writes the stable pointer and offset.
ErrCode slab_ring_alloc_str(SlabRing *ring, StrSlice text, char **out_ptr, uint32_t *out_offset);

// Releases an entry previously allocated at `offset`. Safe to call in FIFO or
// out-of-order sequence; ignores SLAB_RING_INVALID_OFFSET.
void slab_ring_release(SlabRing *ring, uint32_t offset);

// Diagnostic: bytes currently occupied (between tail and head).
size_t slab_ring_used(SlabRing *ring);

#endif
