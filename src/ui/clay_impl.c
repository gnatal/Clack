// The single translation unit that compiles Clay's implementation.
// Built with warnings disabled (third-party code); see CMakeLists.txt.

// Elements with .clip allowed per frame (a patch to third_party/clay.h; upstream
// allows 10). Worst case today: 256 sidebar rows + 200 member rows + visible
// attachment titles in the feed + a few scroll areas. Clay_MinMemorySize()
// accounts for it, so the arena in main.c grows to match.
#define CLAY_MAX_CLIP_ELEMENTS 1024
#define CLAY_IMPLEMENTATION
#include "clay.h"

#include "ui/clay_util.h"

// Part 22: every element with an id laid out in the current frame, in
// document order (the order of Clay's layout element array), for keyboard
// focus and the accessibility tree. Elements without an id are not listed.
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
        // Elements declared in this frame carry generation + 1.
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
