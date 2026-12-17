#ifndef CLACK_UI_A11Y_H
#define CLACK_UI_A11Y_H

// Part 22: a semantic tree of the current frame, for keyboard focus
// navigation and the OS screen-reader bridges (platform/plat_a11y.h).
//
// It is derived from the layout, not declared per widget: every element
// with an id whose hit-test kind is an action becomes a focusable node
// (button, tab, text field), labelled by the text drawn inside it. Text
// outside controls becomes static-text nodes so a screen reader can read
// the channel. Pane membership (sidebar, feed, composer, side panel,
// dialog) drives F6.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "clay.h"
#include "ui/hit.h"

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
    A11Y_PANE_SIDE,     // Thread panel or member list.
    A11Y_PANE_DIALOG,   // An open dialog traps focus.
    A11Y_PANE_COUNT,
} A11yPane;

typedef struct {
    uint32_t id;  // Clay element id hash (0 for static text).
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
    uint64_t hash;  // Changes when roles, labels or positions change.
} A11yTree;

// Classifies an element for the tree (view.c owns the id -> hit mapping).
UiHit ui_hit_for_element(Clay_ElementId id);

void a11y_tree_build(const Clay_RenderCommandArray *commands, float window_w, float window_h, A11yTree *tree);
int32_t a11y_tree_find(const A11yTree *tree, uint32_t id);  // -1 when absent.

// The next focusable node after current_id (0 = from the start), wrapping,
// kept inside the dialog when one is open. 0 when nothing is focusable.
uint32_t a11y_next_focus(const A11yTree *tree, uint32_t current_id, bool is_backwards);
// The first focusable node of the next pane that has one (F6).
uint32_t a11y_next_pane(const A11yTree *tree, uint32_t current_id, bool is_backwards);

#endif
