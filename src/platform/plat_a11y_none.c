// Part 22: platforms without a screen-reader bridge yet (Windows UI
// Automation and Linux AT-SPI2 are tracked in roadmap.md). Keyboard focus
// navigation still works there; only the OS-level tree is missing.
#include "platform/plat_a11y.h"

bool plat_a11y_is_supported(void) {
    return false;
}

bool plat_a11y_screen_reader_active(void) {
    return false;
}

ErrCode plat_a11y_publish(void *native_window, const PlatA11yNode *nodes, size_t count) {
    (void)native_window;
    (void)nodes;
    (void)count;
    return ERR_UNAVAILABLE;
}

bool plat_a11y_take_press(size_t *out_index) {
    (void)out_index;
    return false;
}

void plat_a11y_announce(void *native_window, const char *text) {
    (void)native_window;
    (void)text;
}

void plat_a11y_detach(void *native_window) {
    (void)native_window;
}
