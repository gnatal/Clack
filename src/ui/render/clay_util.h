#ifndef CLACK_UI_CLAY_UTIL_H
#define CLACK_UI_CLAY_UTIL_H

#include <stddef.h>
#include <stdint.h>

#include "clay.h"
#include "core/str.h"

static inline Clay_String clay_str(StrSlice s) {
    Clay_String out = {0};
    out.isStaticallyAllocated = false;
    out.length = (s.len > (size_t)INT32_MAX) ? INT32_MAX : (int32_t)s.len;
    out.chars = s.ptr;
    return out;
}

typedef struct {
    Clay_ElementId id;
    Clay_BoundingBox box;
    uint32_t order;
} ClayElementInfo;

size_t clay_util_list_elements(ClayElementInfo *out, size_t cap);

void clay_util_drop_stale_elements(void);

#endif
