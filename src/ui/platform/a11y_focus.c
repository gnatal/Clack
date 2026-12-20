#include "ui/platform/a11y_focus.h"

#include <stdlib.h>
#include <string.h>

#include "platform/plat_a11y.h"
#include "ui/components/chat/chat_feed.h"
#include "ui/components/chat/emoji_picker.h"
#include "ui/components/chat/thread_panel.h"
#include "ui/components/panels/profile_panel.h"
#include "ui/platform/a11y.h"
#include "ui/render/clay_util.h"
#include "ui/render/render.h"
#include "ui/theme/theme.h"

#define A11Y_SR_POLL_MS 1000u

struct A11yFocus {
    void *native_window;
    A11yTree *tree;
    Clay_RenderCommandArray commands;
    float window_w;
    float window_h;
    bool has_layout;
    uint32_t focus_id;
    bool is_active;
    bool should_swallow_space;
    bool is_reader_active;
    uint64_t reader_checked_ms;
    uint64_t published_hash;
    uint32_t published_focus;
};

ErrCode a11y_focus_create(SDL_Window *window, A11yFocus **out_focus) {
    if (out_focus == NULL) {
        return ERR_INVALID_ARG;
    }
    A11yFocus *f = calloc(1, sizeof(*f));
    if (f == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (window != NULL) {
#if defined(__APPLE__)
        f->native_window = SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                  SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
#elif defined(_WIN32)
        f->native_window = SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                  SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
#else
        f->native_window = (void *)window;
#endif
    }
    *out_focus = f;
    return ERR_OK;
}

void a11y_focus_destroy(A11yFocus **focus) {
    if (focus == NULL || *focus == NULL) {
        return;
    }
    if ((*focus)->native_window != NULL) {
        plat_a11y_detach((*focus)->native_window);
    }
    free((*focus)->tree);
    free(*focus);
    *focus = NULL;
}

static A11yTree *a11y_focus_tree(A11yFocus *f) {
    if (!f->has_layout) {
        return NULL;
    }
    if (f->tree == NULL) {
        f->tree = calloc(1, sizeof(*f->tree));
        if (f->tree == NULL) {
            return NULL;
        }
    }
    a11y_tree_build(&f->commands, f->window_w, f->window_h, f->tree);
    return f->tree;
}

static void a11y_focus_press(A11yFocus *f, AppState *state, const A11yNode *node) {
    UiHit hit = node->hit;
    if (node->role == A11Y_ROLE_TEXT_FIELD) {
        f->is_active = false;
    }
    app_handle_click(state, &hit);
    state->needs_redraw = true;
}

static void a11y_focus_scroll_container(const char *id_name, Clay_BoundingBox item) {
    Clay_ElementId id = Clay_GetElementId(clay_str(str_from_cstr(id_name)));
    Clay_ElementData elem = Clay_GetElementData(id);
    if (!elem.found) {
        return;
    }
    float cx = item.x + item.width * 0.5f;
    if (cx < elem.boundingBox.x || cx >= elem.boundingBox.x + elem.boundingBox.width) {
        return;
    }
    Clay_ScrollContainerData sc = Clay_GetScrollContainerData(id);
    if (!sc.found || sc.scrollPosition == NULL ||
        sc.contentDimensions.height <= sc.scrollContainerDimensions.height) {
        return;
    }
    sc.scrollPosition->y = a11y_scroll_target_y(item.y, item.height, elem.boundingBox.y,
                                                elem.boundingBox.height, sc.scrollPosition->y,
                                                sc.contentDimensions.height);
}

static void a11y_focus_scroll_into_view(const A11yTree *tree, const A11yNode *node) {
    static const char *const DIALOG_SCROLLS[] = {
        "SettingsBodyScroll",
        "ChannelModalScroll",
        "AdminConsoleScroll",
    };
    static const char *const PANE_SCROLLS[] = {
        "ChannelList",
        CHAT_FEED_ID,
        THREAD_PANEL_LIST_ID,
        "ThreadsViewList",
        "ActivityView",
        "LaterScroll",
        "ScheduledScroll",
        "PinsPanelList",
        "MemberListBody",
        PROFILE_PANEL_BODY_ID,
        EMOJI_PICKER_GRID_ID,
    };
    if (tree->has_dialog && node->pane == A11Y_PANE_DIALOG) {
        for (size_t i = 0; i < sizeof(DIALOG_SCROLLS) / sizeof(DIALOG_SCROLLS[0]); i++) {
            a11y_focus_scroll_container(DIALOG_SCROLLS[i], node->box);
        }
        return;
    }
    for (size_t i = 0; i < sizeof(PANE_SCROLLS) / sizeof(PANE_SCROLLS[0]); i++) {
        a11y_focus_scroll_container(PANE_SCROLLS[i], node->box);
    }
}

static bool a11y_focus_move(A11yFocus *f, AppState *state, bool is_pane, bool is_backwards) {
    const A11yTree *tree = a11y_focus_tree(f);
    if (tree == NULL) {
        return false;
    }
    uint32_t from = f->is_active ? f->focus_id : 0u;
    uint32_t next = is_pane ? a11y_next_pane(tree, from, is_backwards) : a11y_next_focus(tree, from, is_backwards);
    if (next == 0) {
        return false;
    }
    f->focus_id = next;
    f->is_active = true;
    int32_t at = a11y_tree_find(tree, next);
    if (at >= 0) {
        a11y_focus_scroll_into_view(tree, &tree->nodes[at]);
    }
    state->needs_redraw = true;
    return true;
}

static bool a11y_focus_tab_starts(const AppState *state) {
    return state->modal == MODAL_NONE && state->input.len == 0 && !state->is_picker_open;
}

bool a11y_focus_handle_key(A11yFocus *f, AppState *state, const SDL_KeyboardEvent *key) {
    if (f == NULL || state == NULL) {
        return false;
    }
    bool is_shift = (key->mod & SDL_KMOD_SHIFT) != 0;
    switch (key->key) {
    case SDLK_F6: return a11y_focus_move(f, state, true, is_shift);
    case SDLK_TAB:
        if (!f->is_active && !a11y_focus_tab_starts(state)) {
            return false;
        }
        return a11y_focus_move(f, state, false, is_shift);
    case SDLK_ESCAPE:
        if (!f->is_active) {
            return false;
        }
        f->is_active = false;
        state->needs_redraw = true;
        return true;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SPACE: {
        if (!f->is_active) {
            return false;
        }
        const A11yTree *tree = a11y_focus_tree(f);
        int32_t at = (tree != NULL) ? a11y_tree_find(tree, f->focus_id) : -1;
        if (at < 0) {
            return false;
        }
        f->should_swallow_space = key->key == SDLK_SPACE;
        a11y_focus_press(f, state, &tree->nodes[at]);
        return true;
    }
    default: return false;
    }
}

bool a11y_focus_swallows_text(A11yFocus *f, const SDL_TextInputEvent *text) {
    if (f == NULL || !f->should_swallow_space) {
        return false;
    }
    f->should_swallow_space = false;
    return text->text != NULL && strcmp(text->text, " ") == 0;
}

void a11y_focus_on_pointer(A11yFocus *f) {
    if (f != NULL) {
        f->is_active = false;
    }
}

static PlatA11yRole a11y_focus_plat_role(A11yRole role) {
    switch (role) {
    case A11Y_ROLE_BUTTON:      return PLAT_A11Y_BUTTON;
    case A11Y_ROLE_TAB:         return PLAT_A11Y_TAB;
    case A11Y_ROLE_TEXT_FIELD:  return PLAT_A11Y_TEXT_FIELD;
    case A11Y_ROLE_STATIC_TEXT: return PLAT_A11Y_STATIC_TEXT;
    }
    return PLAT_A11Y_STATIC_TEXT;
}

static void a11y_focus_publish(A11yFocus *f, const A11yTree *tree) {
    uint32_t focus = f->is_active ? f->focus_id : 0u;
    if (tree->hash == f->published_hash && focus == f->published_focus) {
        return;
    }
    PlatA11yNode *nodes = calloc((tree->count > 0) ? tree->count : 1u, sizeof(*nodes));
    if (nodes == NULL) {
        return;
    }
    for (uint32_t i = 0; i < tree->count; i++) {
        const A11yNode *n = &tree->nodes[i];
        nodes[i] = (PlatA11yNode){.role = a11y_focus_plat_role(n->role), .label = n->label, .x = n->box.x,
                                  .y = n->box.y, .w = n->box.width, .h = n->box.height,
                                  .is_focused = focus != 0 && n->id == focus};
    }
    if (plat_a11y_publish(f->native_window, nodes, tree->count) == ERR_OK) {
        f->published_hash = tree->hash;
        f->published_focus = focus;
    }
    free(nodes);
}

void a11y_focus_after_render(A11yFocus *f, AppState *state, SDL_Renderer *renderer, UiText *text,
                             Clay_RenderCommandArray commands, float window_w, float window_h) {
    if (f == NULL || state == NULL) {
        return;
    }
    f->commands = commands;
    f->window_w = window_w;
    f->window_h = window_h;
    f->has_layout = true;
    uint64_t now = SDL_GetTicks();
    if (plat_a11y_is_supported() && (f->reader_checked_ms == 0 || now - f->reader_checked_ms >= A11Y_SR_POLL_MS)) {
        f->reader_checked_ms = now;
        f->is_reader_active = plat_a11y_screen_reader_active();
    }
    if (!f->is_active && !f->is_reader_active) {
        return;
    }
    const A11yTree *tree = a11y_focus_tree(f);
    if (tree == NULL) {
        return;
    }
    if (f->is_active) {
        int32_t at = a11y_tree_find(tree, f->focus_id);
        if (at < 0) {
            f->focus_id = a11y_next_focus(tree, 0, false);
            at = a11y_tree_find(tree, f->focus_id);
        }
        if (at >= 0) {
            ui_render_focus_ring(renderer, text, tree->nodes[at].box, THEME_FOCUS_BORDER);
        }
    }
    if (f->is_reader_active && f->native_window != NULL) {
        a11y_focus_publish(f, tree);
    }
}

void a11y_focus_poll_screen_reader(A11yFocus *f, AppState *state) {
    size_t index = 0;
    if (f == NULL || state == NULL || !plat_a11y_take_press(&index)) {
        return;
    }
    if (f->tree != NULL && index < f->tree->count && f->tree->nodes[index].role != A11Y_ROLE_STATIC_TEXT) {
        a11y_focus_press(f, state, &f->tree->nodes[index]);
    }
}
