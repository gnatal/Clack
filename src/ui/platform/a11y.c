#include "ui/platform/a11y.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/i18n.h"
#include "ui/render/clay_util.h"
#include "ui/components/chat/input_bar.h"
#include "ui/components/dialogs/modals.h"
#include "ui/components/chat/thread_panel.h"

#define A11Y_MAX_ELEMENTS 4096u

static ClayElementInfo s_elements[A11Y_MAX_ELEMENTS];

typedef struct {
    A11yPane pane;
    const char *id;
} A11yPaneRoot;

static const A11yPaneRoot PANE_ROOTS[] = {
    {A11Y_PANE_DIALOG, MODAL_PANEL_ID},
    {A11Y_PANE_COMPOSER, INPUT_BAR_ID},
    {A11Y_PANE_SIDE, THREAD_PANEL_ID},
    {A11Y_PANE_SIDE, "MemberList"},
    {A11Y_PANE_SIDEBAR, "Sidebar"},
    {A11Y_PANE_FEED, "ChatPane"},
};

typedef struct {
    Clay_BoundingBox box[sizeof(PANE_ROOTS) / sizeof(PANE_ROOTS[0])];
    bool is_present[sizeof(PANE_ROOTS) / sizeof(PANE_ROOTS[0])];
} A11yPanes;

static bool a11y_box_contains(Clay_BoundingBox box, float x, float y) {
    return x >= box.x && y >= box.y && x < box.x + box.width && y < box.y + box.height;
}

static A11yPane a11y_pane_of(const A11yPanes *panes, Clay_BoundingBox box) {
    float cx = box.x + box.width * 0.5f;
    float cy = box.y + box.height * 0.5f;
    for (size_t i = 0; i < sizeof(PANE_ROOTS) / sizeof(PANE_ROOTS[0]); i++) {
        if (panes->is_present[i] && a11y_box_contains(panes->box[i], cx, cy)) {
            return PANE_ROOTS[i].pane;
        }
    }
    for (size_t i = 0; i < sizeof(PANE_ROOTS) / sizeof(PANE_ROOTS[0]); i++) {
        if (!panes->is_present[i] || PANE_ROOTS[i].pane == A11Y_PANE_COMPOSER) {
            continue;
        }
        if (cx >= panes->box[i].x && cx < panes->box[i].x + panes->box[i].width) {
            return PANE_ROOTS[i].pane;
        }
    }
    return A11Y_PANE_NONE;
}

static void a11y_find_panes(A11yPanes *panes) {
    for (size_t i = 0; i < sizeof(PANE_ROOTS) / sizeof(PANE_ROOTS[0]); i++) {
        Clay_ElementData data = Clay_GetElementData(Clay_GetElementId(clay_str(str_from_cstr(PANE_ROOTS[i].id))));
        panes->is_present[i] = data.found;
        panes->box[i] = data.boundingBox;
    }
}

static A11yRole a11y_role_of(UiHitKind kind) {
    switch (kind) {
    case UI_HIT_MODAL_FIELD:
    case UI_HIT_COMPOSER_FIELD:
    case UI_HIT_THREAD_FIELD:  return A11Y_ROLE_TEXT_FIELD;
    case UI_HIT_SETTINGS_TAB:
    case UI_HIT_AUTH_MODE:
    case UI_HIT_PICKER_TAB:    return A11Y_ROLE_TAB;
    default:                   return A11Y_ROLE_BUTTON;
    }
}

static const char *a11y_fallback_label(UiHitKind kind) {
    switch (kind) {
    case UI_HIT_MODAL_CLOSE:   return TR("Close");
    case UI_HIT_SETTINGS_OPEN: return TR("Preferences");
    case UI_HIT_INPUT_SEND:    return TR("Send");
    case UI_HIT_ATTACH:        return TR("Attach a file");
    case UI_HIT_EMOJI_BUTTON:  return TR("Emoji");
    case UI_HIT_THREAD_CLOSE:  return TR("Close thread");
    case UI_HIT_CALL_VOICE:    return TR("Start a voice call");
    case UI_HIT_CALL_VIDEO:    return TR("Start a video call");
    case UI_HIT_NEW_DM:        return TR("New message");
    case UI_HIT_NEW_CHANNEL:         return TR("New channel");
    case UI_HIT_AVATAR_CROP:         return TR("Photo crop");
    case UI_HIT_AVATAR_ZOOM:         return TR("Photo zoom");
    case UI_HIT_CALL_SHARED_SCREEN:  return TR("Shared screen");
    case UI_HIT_STAGE_ERROR_DISMISS: return TR("Dismiss");
    default:                         return TR("Button");
    }
}

static int a11y_order_cmp(const void *a, const void *b) {
    uint32_t oa = ((const ClayElementInfo *)a)->order;
    uint32_t ob = ((const ClayElementInfo *)b)->order;
    return (oa > ob) - (oa < ob);
}

static bool a11y_is_visible(Clay_BoundingBox box, float window_w, float window_h) {
    return box.width >= 2.0f && box.height >= 2.0f && box.x < window_w && box.y < window_h &&
           box.x + box.width > 0.0f && box.y + box.height > 0.0f;
}

static bool a11y_is_control_eligible(Clay_BoundingBox box, float window_w) {
    return box.width >= 2.0f && box.height >= 2.0f && box.x < window_w && box.x + box.width > 0.0f;
}

static void a11y_add_controls(A11yTree *tree, const A11yPanes *panes, float window_w, float window_h) {
    (void)window_h;
    size_t count = clay_util_list_elements(s_elements, A11Y_MAX_ELEMENTS);
    qsort(s_elements, count, sizeof(s_elements[0]), a11y_order_cmp);
    for (size_t i = 0; i < count && tree->count < A11Y_MAX_NODES; i++) {
        const ClayElementInfo *e = &s_elements[i];
        if (!a11y_is_control_eligible(e->box, window_w)) {
            continue;
        }
        UiHit hit = ui_hit_for_element(e->id);
        if (hit.kind == UI_HIT_NONE) {
            continue;
        }
        A11yNode *node = &tree->nodes[tree->count++];
        memset(node, 0, sizeof(*node));
        node->id = e->id.id;
        node->hit = hit;
        node->role = a11y_role_of(hit.kind);
        node->box = e->box;
        node->pane = a11y_pane_of(panes, e->box);
        tree->has_dialog = tree->has_dialog || node->pane == A11Y_PANE_DIALOG;
    }
}

static void a11y_append(char *label, Clay_StringSlice text) {
    size_t used = strlen(label);
    if (used > 0 && used + 1u < A11Y_LABEL_MAX) {
        label[used++] = ' ';
    }
    size_t take = (size_t)((text.length > 0) ? text.length : 0);
    if (take > A11Y_LABEL_MAX - 1u - used) {
        take = A11Y_LABEL_MAX - 1u - used;
        while (take > 0 && ((unsigned char)text.chars[take] & 0xC0u) == 0x80u) {
            take--;
        }
    }
    memcpy(&label[used], text.chars, take);
    label[used + take] = '\0';
}

static A11yNode *a11y_owner(A11yTree *tree, uint32_t control_count, Clay_BoundingBox text) {
    float cx = text.x + text.width * 0.5f;
    float cy = text.y + text.height * 0.5f;
    A11yNode *best = NULL;
    for (uint32_t i = 0; i < control_count; i++) {
        A11yNode *n = &tree->nodes[i];
        bool is_smaller = best == NULL || n->box.width * n->box.height < best->box.width * best->box.height;
        if (a11y_box_contains(n->box, cx, cy) && is_smaller) {
            best = n;
        }
    }
    return best;
}

static void a11y_add_text(A11yTree *tree, const A11yPanes *panes, const Clay_RenderCommandArray *commands,
                          float window_w, float window_h) {
    uint32_t control_count = tree->count;
    A11yNode *last_static = NULL;
    for (int32_t i = 0; i < commands->length; i++) {
        const Clay_RenderCommand *cmd = &commands->internalArray[i];
        if (cmd->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT || !a11y_is_visible(cmd->boundingBox, window_w, window_h)) {
            continue;
        }
        Clay_StringSlice text = cmd->renderData.text.stringContents;
        A11yNode *owner = a11y_owner(tree, control_count, cmd->boundingBox);
        if (owner != NULL) {
            a11y_append(owner->label, text);
            continue;
        }
        bool is_continuation = last_static != NULL &&
                               cmd->boundingBox.y - (last_static->box.y + last_static->box.height) < 4.0f &&
                               cmd->boundingBox.y >= last_static->box.y;
        if (!is_continuation) {
            if (tree->count >= A11Y_MAX_NODES) {
                continue;
            }
            last_static = &tree->nodes[tree->count++];
            memset(last_static, 0, sizeof(*last_static));
            last_static->role = A11Y_ROLE_STATIC_TEXT;
            last_static->box = cmd->boundingBox;
            last_static->pane = a11y_pane_of(panes, cmd->boundingBox);
        } else {
            float bottom = cmd->boundingBox.y + cmd->boundingBox.height;
            last_static->box.height = bottom - last_static->box.y;
        }
        a11y_append(last_static->label, text);
    }
}

static uint64_t a11y_hash_bytes(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = data;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ p[i]) * 1099511628211ull;
    }
    return h;
}

static uint64_t a11y_tree_hash(const A11yTree *tree) {
    uint64_t h = 14695981039346656037ull;
    for (uint32_t i = 0; i < tree->count; i++) {
        const A11yNode *n = &tree->nodes[i];
        int32_t geometry[4] = {(int32_t)n->box.x, (int32_t)n->box.y, (int32_t)n->box.width, (int32_t)n->box.height};
        h = a11y_hash_bytes(h, &n->role, sizeof(n->role));
        h = a11y_hash_bytes(h, geometry, sizeof(geometry));
        h = a11y_hash_bytes(h, n->label, strlen(n->label));
    }
    return h;
}

void a11y_tree_build(const Clay_RenderCommandArray *commands, float window_w, float window_h, A11yTree *tree) {
    tree->count = 0;
    tree->has_dialog = false;
    A11yPanes panes = {0};
    a11y_find_panes(&panes);
    a11y_add_controls(tree, &panes, window_w, window_h);
    a11y_add_text(tree, &panes, commands, window_w, window_h);
    for (uint32_t i = 0; i < tree->count; i++) {
        A11yNode *n = &tree->nodes[i];
        if (n->role != A11Y_ROLE_STATIC_TEXT && n->label[0] == '\0') {
            snprintf(n->label, sizeof(n->label), "%s", a11y_fallback_label(n->hit.kind));
        }
    }
    tree->hash = a11y_tree_hash(tree);
}

int32_t a11y_tree_find(const A11yTree *tree, uint32_t id) {
    for (uint32_t i = 0; id != 0 && i < tree->count; i++) {
        if (tree->nodes[i].id == id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static bool a11y_is_focusable(const A11yTree *tree, const A11yNode *n) {
    return n->role != A11Y_ROLE_STATIC_TEXT && (!tree->has_dialog || n->pane == A11Y_PANE_DIALOG);
}

uint32_t a11y_next_focus(const A11yTree *tree, uint32_t current_id, bool is_backwards) {
    int32_t count = (int32_t)tree->count;
    int32_t at = a11y_tree_find(tree, current_id);
    for (int32_t step = 1; step <= count; step++) {
        int32_t base = (at < 0) ? (is_backwards ? 0 : -1) : at;
        int32_t i = is_backwards ? base - step : base + step;
        i = ((i % count) + count) % count;
        if (a11y_is_focusable(tree, &tree->nodes[i])) {
            return tree->nodes[i].id;
        }
    }
    return 0;
}

float a11y_scroll_target_y(float item_top, float item_height, float view_top, float view_height,
                           float current_scroll_y, float content_height) {
    if (view_height <= 0.0f || content_height <= view_height) {
        return 0.0f;
    }
    float pad = (view_height * 0.25f < 12.0f) ? (view_height * 0.25f) : 12.0f;
    float safe_top = view_top + pad;
    float safe_bottom = view_top + view_height - pad;
    float delta = 0.0f;
    if (item_top < safe_top) {
        delta = safe_top - item_top;
    } else if (item_top + item_height > safe_bottom) {
        delta = safe_bottom - (item_top + item_height);
    }
    float next = current_scroll_y + delta;
    float min_y = -(content_height - view_height);
    if (next < min_y) {
        next = min_y;
    }
    if (next > 0.0f) {
        next = 0.0f;
    }
    return next;
}

uint32_t a11y_next_pane(const A11yTree *tree, uint32_t current_id, bool is_backwards) {
    if (tree->has_dialog) {
        return a11y_next_focus(tree, 0, false);
    }
    static const A11yPane ORDER[] = {A11Y_PANE_SIDEBAR, A11Y_PANE_FEED, A11Y_PANE_COMPOSER, A11Y_PANE_SIDE};
    const int32_t pane_count = (int32_t)(sizeof(ORDER) / sizeof(ORDER[0]));
    int32_t at = a11y_tree_find(tree, current_id);
    int32_t current = -1;
    for (int32_t p = 0; at >= 0 && p < pane_count; p++) {
        current = (tree->nodes[at].pane == ORDER[p]) ? p : current;
    }
    for (int32_t step = 1; step <= pane_count; step++) {
        int32_t base = (current < 0) ? (is_backwards ? 0 : -1) : current;
        int32_t p = (((is_backwards ? base - step : base + step) % pane_count) + pane_count) % pane_count;
        for (uint32_t i = 0; i < tree->count; i++) {
            const A11yNode *n = &tree->nodes[i];
            if (n->pane == ORDER[p] && a11y_is_focusable(tree, n)) {
                return n->id;
            }
        }
    }
    return 0;
}
