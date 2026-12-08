#include "core/slab_ring.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define SLAB_ALIGN       8u
#define SLAB_STATE_LIVE  1u
#define SLAB_STATE_FREED 2u
#define SLAB_STATE_WRAP  3u

typedef struct {
    uint32_t total_len;  // Including this 8-byte header, aligned to SLAB_ALIGN.
    uint32_t state;
} SlabHeader;

_Static_assert(sizeof(SlabHeader) == SLAB_ALIGN, "SlabHeader must match alignment");

struct SlabRing {
    pthread_mutex_t lock;
    uint8_t *base;
    uint32_t capacity;
    uint32_t head;  // Write cursor in [0, capacity).
    uint32_t tail;  // Read/reclaim cursor in [0, capacity).
    uint32_t used;  // Bytes between tail and head (0..capacity).
};

static uint32_t slab_align_up(size_t n) {
    return (uint32_t)((n + (SLAB_ALIGN - 1u)) & ~(size_t)(SLAB_ALIGN - 1u));
}

static SlabHeader *slab_hdr_at(SlabRing *ring, uint32_t offset) {
    // offset is always a multiple of SLAB_ALIGN and base is calloc-aligned.
    return (SlabHeader *)(void *)&ring->base[offset];
}

ErrCode slab_ring_create(size_t capacity_bytes, SlabRing **out_ring) {
    if (out_ring == NULL || capacity_bytes < 64u || capacity_bytes > (size_t)UINT32_MAX / 2u) {
        return ERR_INVALID_ARG;
    }
    uint32_t cap = slab_align_up(capacity_bytes);
    SlabRing *ring = calloc(1, sizeof(*ring));
    if (ring == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    ring->base = calloc(1, cap);
    if (ring->base == NULL) {
        free(ring);
        return ERR_OUT_OF_MEMORY;
    }
    if (pthread_mutex_init(&ring->lock, NULL) != 0) {
        free(ring->base);
        free(ring);
        return ERR_IO;
    }
    ring->capacity = cap;
    *out_ring = ring;
    return ERR_OK;
}

void slab_ring_destroy(SlabRing **ring) {
    if (ring == NULL || *ring == NULL) {
        return;
    }
    SlabRing *r = *ring;
    pthread_mutex_destroy(&r->lock);
    free(r->base);
    r->base = NULL;
    free(r);
    *ring = NULL;
}

static void slab_reclaim_locked(SlabRing *ring) {
    while (ring->used > 0) {
        SlabHeader *hdr = slab_hdr_at(ring, ring->tail);
        if (hdr->state == SLAB_STATE_LIVE) {
            break;
        }
        uint32_t step = hdr->total_len;
        if (hdr->state == SLAB_STATE_WRAP) {
            ring->used -= step;
            ring->tail = 0;
            continue;
        }
        ring->used -= step;
        ring->tail += step;
        if (ring->tail >= ring->capacity) {
            ring->tail = 0;
        }
    }
    if (ring->used == 0) {
        ring->head = 0;
        ring->tail = 0;
    }
}

ErrCode slab_ring_alloc_str(SlabRing *ring, StrSlice text, char **out_ptr, uint32_t *out_offset) {
    if (ring == NULL || out_ptr == NULL || out_offset == NULL || (text.ptr == NULL && text.len > 0)) {
        return ERR_INVALID_ARG;
    }
    if (text.len > (size_t)ring->capacity - sizeof(SlabHeader) - 1u) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint32_t need = slab_align_up(sizeof(SlabHeader) + text.len + 1u);
    pthread_mutex_lock(&ring->lock);
    slab_reclaim_locked(ring);

    uint32_t offset = SLAB_RING_INVALID_OFFSET;
    uint32_t free_bytes = ring->capacity - ring->used;
    if (need <= free_bytes) {
        if (ring->head >= ring->tail) {
            uint32_t to_end = ring->capacity - ring->head;
            if (to_end >= need) {
                offset = ring->head;
            } else if (ring->tail >= need) {
                // Mark the trailing gap as wrap padding so reclaim jumps to 0.
                SlabHeader *wrap = slab_hdr_at(ring, ring->head);
                wrap->total_len = to_end;
                wrap->state = SLAB_STATE_WRAP;
                ring->used += to_end;
                ring->head = 0;
                offset = 0;
            }
        } else {
            // head < tail: contiguous free span is [head, tail).
            if (ring->tail - ring->head >= need) {
                offset = ring->head;
            }
        }
    }

    if (offset == SLAB_RING_INVALID_OFFSET) {
        pthread_mutex_unlock(&ring->lock);
        return ERR_QUEUE_FULL;
    }

    SlabHeader *hdr = slab_hdr_at(ring, offset);
    hdr->total_len = need;
    hdr->state = SLAB_STATE_LIVE;
    char *dst = (char *)&ring->base[offset + sizeof(SlabHeader)];
    if (text.len > 0) {
        memcpy(dst, text.ptr, text.len);
    }
    dst[text.len] = '\0';
    ring->head = offset + need;
    if (ring->head >= ring->capacity) {
        ring->head = 0;
    }
    ring->used += need;
    pthread_mutex_unlock(&ring->lock);

    *out_ptr = dst;
    *out_offset = offset;
    return ERR_OK;
}

void slab_ring_release(SlabRing *ring, uint32_t offset) {
    if (ring == NULL || offset == SLAB_RING_INVALID_OFFSET) {
        return;
    }
    pthread_mutex_lock(&ring->lock);
    if (offset < ring->capacity && (offset % SLAB_ALIGN) == 0) {
        SlabHeader *hdr = slab_hdr_at(ring, offset);
        if (hdr->state == SLAB_STATE_LIVE) {
            hdr->state = SLAB_STATE_FREED;
            slab_reclaim_locked(ring);
        }
    }
    pthread_mutex_unlock(&ring->lock);
}

size_t slab_ring_used(SlabRing *ring) {
    if (ring == NULL) {
        return 0;
    }
    pthread_mutex_lock(&ring->lock);
    size_t used = ring->used;
    pthread_mutex_unlock(&ring->lock);
    return used;
}
