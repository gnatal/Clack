#include "ui/virtual_list.h"

// The window holds at most ~1000 rows, so linear prefix sums each frame cost
// microseconds; no index structure is needed.

float virtual_list_offset_of(const float *heights, size_t count, size_t index) {
    float offset = 0.0f;
    size_t end = (index < count) ? index : count;
    for (size_t i = 0; i < end; i++) {
        offset += heights[i];
    }
    return offset;
}

size_t virtual_list_index_at(const float *heights, size_t count, float offset, float *out_row_top) {
    float top = 0.0f;
    for (size_t i = 0; i < count; i++) {
        if (offset < top + heights[i] || i + 1 == count) {
            *out_row_top = top;
            return i;
        }
        top += heights[i];
    }
    *out_row_top = 0.0f;
    return 0;
}

VirtualRange virtual_list_range(const float *heights, size_t count, float scroll, float viewport,
                                float overscan) {
    VirtualRange r = {0};
    float view_top = scroll - overscan;
    float view_bottom = scroll + viewport + overscan;
    float top = 0.0f;
    size_t i = 0;
    // Skip rows that end above the visible band.
    while (i < count && top + heights[i] <= view_top) {
        top += heights[i];
        i++;
    }
    r.first = i;
    r.top_pad = top;
    // Take rows that start inside the visible band.
    while (i < count && top < view_bottom) {
        top += heights[i];
        i++;
    }
    r.end = i;
    float rest = 0.0f;
    for (; i < count; i++) {
        rest += heights[i];
    }
    r.bottom_pad = rest;
    r.total = top + rest;
    return r;
}
