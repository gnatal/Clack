#include "ui/app/input/app_input_internal.h"

static bool app_shortcut_format_kind(SDL_Keycode key, bool is_shift, InputFormatKind *out_kind) {
    switch (key) {
    case SDLK_B: *out_kind = INPUT_FMT_BOLD; return !is_shift;
    case SDLK_I: *out_kind = INPUT_FMT_ITALIC; return !is_shift;
    case SDLK_X: *out_kind = INPUT_FMT_STRIKE; return is_shift;
    case SDLK_C: *out_kind = INPUT_FMT_CODE_BLOCK; return is_shift;
    case SDLK_K: *out_kind = INPUT_FMT_LINK; return is_shift;
    default:     return false;
    }
}

static bool app_shortcut_format(AppState *state, SDL_Keycode key, bool is_shift) {
    InputFormatKind kind = INPUT_FMT_BOLD;
    if (!app_shortcut_format_kind(key, is_shift, &kind)) {
        return false;
    }
    state->needs_redraw |= input_edit_apply_format(app_focused_input(state), kind);
    app_draft_save_active(state);
    return true;
}

static bool app_shortcut_zoom(AppState *state, SDL_Keycode key) {
    switch (key) {
    case SDLK_EQUALS:
    case SDLK_PLUS:
    case SDLK_KP_PLUS:
        app_prefs_step_zoom(state, (int32_t)UI_ZOOM_STEP_PCT);
        return true;
    case SDLK_MINUS:
    case SDLK_KP_MINUS:
        app_prefs_step_zoom(state, -(int32_t)UI_ZOOM_STEP_PCT);
        return true;
    case SDLK_0:
    case SDLK_KP_0:
        app_prefs_set_zoom(state, UI_ZOOM_DEFAULT_PCT);
        return true;
    default:
        return false;
    }
}

bool app_handle_shortcut(AppState *state, SDL_Keycode key, SDL_Keymod mod) {
    if (state->modal == MODAL_NONE && app_shortcut_format(state, key, (mod & SDL_KMOD_SHIFT) != 0)) {
        return true;
    }
    if (app_shortcut_zoom(state, key)) {
        return true;
    }
    switch (key) {
    case SDLK_V: app_paste(state); return true;
    case SDLK_C: app_copy(state, false); return true;
    case SDLK_X: app_copy(state, true); return true;
    case SDLK_A: app_select_all(state); return true;
    case SDLK_N: app_modal_open(state, MODAL_CREATE_CHANNEL); return true;
    case SDLK_K: app_modal_open(state, MODAL_QUICK_SWITCHER); return true;
    case SDLK_SLASH: app_modal_open(state, MODAL_SHORTCUTS); return true;
    case SDLK_LEFTBRACKET: app_nav_back(state); return true;
    case SDLK_RIGHTBRACKET: app_nav_forward(state); return true;
    case SDLK_I: app_modal_open(state, MODAL_INVITE); return true;
    case SDLK_O: app_media_pick_file_in(state, state->thread.is_open && state->thread.has_focus); return true;
    case SDLK_COMMA:
        state->settings_tab = SETTINGS_TAB_APPEARANCE;
        app_modal_open(state, MODAL_PROFILE);
        return true;
    case SDLK_E:
        app_emoji_open_picker_in(state, 0, state->thread.is_open && state->thread.has_focus);
        return true;
    case SDLK_F: app_modal_open(state, MODAL_SEARCH); return true;
    default:     return false;
    }
}
