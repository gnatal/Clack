#ifndef CLACK_UI_VIRTUAL_LIST_H
#define CLACK_UI_VIRTUAL_LIST_H

#include <stddef.h>

// Virtualized scrolling math for a vertical list of variable-height rows.
// Pure functions over an array of row heights, unit tested.
//
// Only rows in [first, end) are laid out; spacers of top_pad and bottom_pad
// stand in for everything else, so the scroll container keeps the full
// content height while layout cost depends only on the viewport.

typedef struct {
    size_t first;      // First row to lay out.
    size_t end;        // One past the last row to lay out.
    float top_pad;     // Height of rows [0, first).
    float bottom_pad;  // Height of rows [end, count).
    float total;       // Height of all rows.
} VirtualRange;

// scroll: distance from the content top to the viewport top (>= 0).
// overscan: extra pixels laid out above and below to hide pop-in.
VirtualRange virtual_list_range(const float *heights, size_t count, float scroll, float viewport,
                                float overscan);

// Top offset of row `index` (index == count gives the total height).
float virtual_list_offset_of(const float *heights, size_t count, size_t index);

// Row containing content offset `offset` (clamped), and that row's top.
size_t virtual_list_index_at(const float *heights, size_t count, float offset, float *out_row_top);

#endif
