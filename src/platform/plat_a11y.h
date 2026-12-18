#ifndef CLACK_PLATFORM_PLAT_A11Y_H
#define CLACK_PLATFORM_PLAT_A11Y_H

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
    const char *label;
    float x;
    float y;
    float w;
    float h;
    bool is_focused;
} PlatA11yNode;

bool plat_a11y_is_supported(void);
bool plat_a11y_screen_reader_active(void);
ErrCode plat_a11y_publish(void *native_window, const PlatA11yNode *nodes, size_t count);
bool plat_a11y_take_press(size_t *out_index);
void plat_a11y_announce(void *native_window, const char *text);
void plat_a11y_detach(void *native_window);

#endif
