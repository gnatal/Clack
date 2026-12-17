#include "core/grow.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define GROW_MIN_CAPACITY 8u

static size_t grow_next_capacity(size_t current, size_t needed, size_t max_count) {
    size_t next = (current < GROW_MIN_CAPACITY) ? GROW_MIN_CAPACITY : current;
    while (next < needed) {
        if (next > max_count / 2u) {
            return max_count;
        }
        next *= 2u;
    }
    return (next > max_count) ? max_count : next;
}

ErrCode grow_reserve(void **items, size_t *capacity, size_t needed, size_t elem_size, size_t max_count) {
    if (items == NULL || capacity == NULL || elem_size == 0) {
        return ERR_INVALID_ARG;
    }
    if (needed <= *capacity && *items != NULL) {
        return ERR_OK;
    }
    if (needed > max_count) {
        return ERR_LIMIT_REACHED;
    }
    size_t next = grow_next_capacity(*capacity, needed, max_count);
    if (next < needed || next > SIZE_MAX / elem_size) {
        return ERR_OUT_OF_MEMORY;
    }
    uint8_t *grown = realloc(*items, next * elem_size);
    if (grown == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t old = (*items == NULL) ? 0u : *capacity;
    memset(&grown[old * elem_size], 0, (next - old) * elem_size);
    *items = grown;
    *capacity = next;
    return ERR_OK;
}
