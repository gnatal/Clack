#define CLAY_MAX_CLIP_ELEMENTS 512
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

static void clay_table_link_item(Clay_Context *context, int32_t index) {
    Clay_LayoutElementHashMapItem *item = &context->layoutElementsHashMapInternal.internalArray[index];
    uint32_t bucket = item->elementId.id % (uint32_t)context->layoutElementsHashMap.capacity;
    item->nextIndex = context->layoutElementsHashMap.internalArray[bucket];
    context->layoutElementsHashMap.internalArray[bucket] = index;
}

void clay_util_drop_stale_elements(void) {
    Clay_Context *context = Clay_GetCurrentContext();
    if (context == NULL || context->layoutElementsHashMapInternal.length < context->layoutElementsHashMapInternal.capacity / 2) {
        return;
    }
    Clay__LayoutElementHashMapItemArray *items = &context->layoutElementsHashMapInternal;
    for (int32_t i = 0; i < context->layoutElementsHashMap.capacity; i++) {
        context->layoutElementsHashMap.internalArray[i] = -1;
    }
    int32_t kept = 0;
    for (int32_t i = 0; i < items->length; i++) {
        if (items->internalArray[i].generation != context->generation + 1) {
            continue;
        }
        Clay__DebugElementData debug = *items->internalArray[i].debugData;
        items->internalArray[kept] = items->internalArray[i];
        items->internalArray[kept].debugData = &context->debugElementData.internalArray[kept];
        *items->internalArray[kept].debugData = debug;
        clay_table_link_item(context, kept);
        kept++;
    }
    items->length = kept;
    context->debugElementData.length = kept;
}
