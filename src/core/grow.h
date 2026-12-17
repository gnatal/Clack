#ifndef CLACK_CORE_GROW_H
#define CLACK_CORE_GROW_H

// Growable heap arrays (Part 22). Tables that used to be allocated at their
// hard cap up front (the directory, drafts, the offline outbox) start empty
// and double on demand, so an idle client only pays for what it holds.
//
// The hard caps stay: grow_reserve refuses to go past max_count, so hostile
// or runaway input still hits ERR_LIMIT_REACHED at the same place as before.
//
// Growth may move the array (realloc): pointers into it stay valid only
// until the next reserve, the same rule the sorted tables already had for
// inserts.

#include <stddef.h>

#include "core/err.h"

// Ensures *items can hold at least `needed` elements of elem_size bytes.
// On growth the capacity doubles (from 8) but never exceeds max_count; new
// slots are zeroed. *items and *capacity are updated only on success.
// ERR_LIMIT_REACHED when needed > max_count, ERR_OUT_OF_MEMORY when realloc
// fails (the old array is kept).
ErrCode grow_reserve(void **items, size_t *capacity, size_t needed, size_t elem_size, size_t max_count);

#endif
