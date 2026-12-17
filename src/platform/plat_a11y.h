#ifndef CLACK_PLATFORM_PLAT_A11Y_H
#define CLACK_PLATFORM_PLAT_A11Y_H

// Part 22: screen-reader bridge. The UI publishes a flat list of nodes
// (window points, top-left origin) and the OS layer mirrors it as native
// accessibility elements: NSAccessibility on macOS. Windows UI Automation
// and Linux AT-SPI2 are not implemented yet (plat_a11y_none.c): there the
// calls are no-ops and plat_a11y_is_supported() is false.
//
// Labels are copied; nothing is retained after the call returns.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef enum {
    PLAT_A11Y_BUTTON,
    PLAT_A11Y_TAB,
    PLAT_A11Y_TEXT_FIELD,
    PLAT_A11Y_STATIC_TEXT,
} PlatA11yRole;

typedef struct {
    PlatA11yRole role;
    const char *label;  // UTF-8.
    float x;
    float y;
    float w;
    float h;
    bool is_focused;
} PlatA11yNode;

bool plat_a11y_is_supported(void);
// A screen reader is running (VoiceOver). Cheap enough to call per frame.
bool plat_a11y_screen_reader_active(void);
// native_window: NSWindow * on macOS (SDL_PROP_WINDOW_COCOA_WINDOW_POINTER).
ErrCode plat_a11y_publish(void *native_window, const PlatA11yNode *nodes, size_t count);
// Index of a node the screen reader pressed since the last call (VO-Space).
// The press also wakes the event loop.
bool plat_a11y_take_press(size_t *out_index);
// Speaks text without moving focus (new message in the open channel).
void plat_a11y_announce(void *native_window, const char *text);
void plat_a11y_detach(void *native_window);

#endif
