#include "ui/app/input/app_input_internal.h"

static void app_dispatch_sdl_event(AppState *state, const SDL_Event *event) {
    switch (event->type) {
    case SDL_EVENT_QUIT:
        state->should_quit = true;
        break;
    case SDL_EVENT_TEXT_INPUT:
        if (!state->viewer.is_open) {
            app_text_insert(state, str_from_cstr(event->text.text));
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        app_handle_key(state, &event->key);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event->button.button == SDL_BUTTON_X1) {
            app_nav_back(state);
        } else if (event->button.button == SDL_BUTTON_X2) {
            app_nav_forward(state);
        }
        break;
    case SDL_EVENT_DROP_FILE:
        app_media_attach_path(state, event->drop.data);
        break;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_EXPOSED:
        state->needs_redraw = true;
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        app_sidebar_drag_cancel(state);
        app_avatar_drag_end(state);
        app_call_draw_end(state);
        app_select_release(state);
        break;
    case SDL_EVENT_AUDIO_DEVICE_ADDED:
    case SDL_EVENT_AUDIO_DEVICE_REMOVED:
    case SDL_EVENT_CAMERA_DEVICE_ADDED:
    case SDL_EVENT_CAMERA_DEVICE_REMOVED:
    case SDL_EVENT_CAMERA_DEVICE_APPROVED:
    case SDL_EVENT_CAMERA_DEVICE_DENIED:
        app_call_on_sdl_event(state, event);
        state->needs_redraw = true;
        break;
    default:
        if (event->type == state->media_event_type) {
            app_media_on_user_event(state, event);
        }
        break;
    }
}

void app_handle_sdl_event(AppState *state, const SDL_Event *event) {
    switch (event->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
        app_presence_note_input(state);
        break;
    default:
        break;
    }
    app_dispatch_sdl_event(state, event);
    if (state->modal == MODAL_SEARCH) {
        app_search_on_query_changed(state);
    } else if (state->modal == MODAL_QUICK_SWITCHER) {
        app_quick_switcher_rebuild(state);
    }
}
