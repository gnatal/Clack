#ifndef CLACK_UI_CLAY_UTIL_H
#define CLACK_UI_CLAY_UTIL_H

#include <stdint.h>

#include "clay.h"
#include "core/str.h"

// Clay strings are int32-length views; our slices are size_t. Text that
// reaches the UI is capped far below INT32_MAX, but clamp defensively anyway.
static inline Clay_String clay_str(StrSlice s) {
    Clay_String out = {0};
    out.isStaticallyAllocated = false;
    out.length = (s.len > (size_t)INT32_MAX) ? INT32_MAX : (int32_t)s.len;
    out.chars = s.ptr;
    return out;
}

#endif
