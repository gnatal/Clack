#ifndef CLACK_UI_A11Y_H
#define CLACK_UI_A11Y_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "clay.h"
#include "ui/render/hit.h"

#define A11Y_MAX_NODES  768u
#define A11Y_LABEL_MAX  160u

typedef enum {
    A11Y_ROLE_BUTTON,
    A11Y_ROLE_TAB,
    A11Y_ROLE_TEXT_FIELD,
    A11Y_ROLE_STATIC_TEXT,
} A11yRole;

typedef enum {
    A11Y_PANE_NONE,
    A11Y_PANE_SIDEBAR,
    A11Y_PANE_FEED,
    A11Y_PANE_COMPOSER,
    A11Y_PANE_SIDE,
    A11Y_PANE_DIALOG,
    A11Y_PANE_COUNT,
} A11yPane;

typedef struct {
    uint32_t id;
    A11yRole role;
    A11yPane pane;
    UiHit hit;
    Clay_BoundingBox box;
    char label[A11Y_LABEL_MAX];
} A11yNode;

typedef struct {
    A11yNode nodes[A11Y_MAX_NODES];
    uint32_t count;
    bool has_dialog;
    uint64_t hash;
} A11yTree;

UiHit ui_hit_for_element(Clay_ElementId id);

void a11y_tree_build(const Clay_RenderCommandArray *commands, float window_w, float window_h, A11yTree *tree);
int32_t a11y_tree_find(const A11yTree *tree, uint32_t id);

uint32_t a11y_next_focus(const A11yTree *tree, uint32_t current_id, bool is_backwards);
uint32_t a11y_next_pane(const A11yTree *tree, uint32_t current_id, bool is_backwards);
float a11y_scroll_target_y(float item_top, float item_height, float view_top, float view_height,
                           float current_scroll_y, float content_height);

#endif
