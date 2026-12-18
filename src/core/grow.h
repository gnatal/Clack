#ifndef CLACK_CORE_GROW_H
#define CLACK_CORE_GROW_H

#include <stddef.h>

#include "core/err.h"

ErrCode grow_reserve(void **items, size_t *capacity, size_t needed, size_t elem_size, size_t max_count);

#endif
