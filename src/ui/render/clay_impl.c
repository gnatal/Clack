#define CLAY_MAX_CLIP_ELEMENTS 1024
#define CLAY_IMPLEMENTATION
#include "clay.h"

#include "ui/render/clay_util.h"

size_t clay_util_list_elements(ClayElementInfo *out, size_t cap) {
    Clay_Context *context = Clay_GetCurrentContext();
    if (context == NULL || out == NULL) {
        return 0;
    }
    const Clay__LayoutElementHashMapItemArray *items = &context->layoutElementsHashMapInternal;
    const Clay_LayoutElement *first = context->layoutElements.internalArray;
    size_t count = 0;
    for (int32_t i = 0; i < items->length && count < cap; i++) {
        const Clay_LayoutElementHashMapItem *item = &items->internalArray[i];
        if (item->generation != context->generation + 1 || item->layoutElement == NULL) {
            continue;
        }
        out[count].id = item->elementId;
        out[count].box = item->boundingBox;
        out[count].order = (uint32_t)(item->layoutElement - first);
        count++;
    }
    return count;
}
