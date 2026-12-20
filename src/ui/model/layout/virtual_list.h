#ifndef CLACK_UI_VIRTUAL_LIST_H
#define CLACK_UI_VIRTUAL_LIST_H

#include <stddef.h>

typedef struct {
    size_t first;
    size_t end;
    float top_pad;
    float bottom_pad;
    float total;
} VirtualRange;

VirtualRange virtual_list_range(const float *heights, size_t count, float scroll, float viewport,
                                float overscan);

float virtual_list_offset_of(const float *heights, size_t count, size_t index);

size_t virtual_list_index_at(const float *heights, size_t count, float offset, float *out_row_top);

#endif
