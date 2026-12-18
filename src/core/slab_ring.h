#ifndef CLACK_CORE_SLAB_RING_H
#define CLACK_CORE_SLAB_RING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define SLAB_RING_INVALID_OFFSET UINT32_MAX

typedef struct SlabRing SlabRing;

ErrCode slab_ring_create(size_t capacity_bytes, SlabRing **out_ring);
void slab_ring_destroy(SlabRing **ring);

ErrCode slab_ring_alloc_str(SlabRing *ring, StrSlice text, char **out_ptr, uint32_t *out_offset);

void slab_ring_release(SlabRing *ring, uint32_t offset);

size_t slab_ring_used(SlabRing *ring);

#endif
