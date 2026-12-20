#ifndef CLACK_UI_APP_INPUT_INTERNAL_H
#define CLACK_UI_APP_INPUT_INTERNAL_H

#include "ui/app/app_internal.h"

void app_modal_clear_fields(AppState *state);
void app_modal_focus(AppState *state, uint32_t field);
void app_modal_cycle_focus(AppState *state, bool is_backwards);
void app_modal_submit(AppState *state);
void app_search_open_selected(AppState *state, uint32_t hit);

void app_send_input(AppState *state);

void app_text_insert(AppState *state, StrSlice text);
void app_paste(AppState *state);
void app_copy(AppState *state, bool should_cut);
void app_select_all(AppState *state);

bool app_handle_shortcut(AppState *state, SDL_Keycode key, SDL_Keymod mod);
void app_handle_key(AppState *state, const SDL_KeyboardEvent *key);

bool app_click_nav(AppState *state, const UiHit *hit);
bool app_click_panel_action(AppState *state, const UiHit *hit);
bool app_click_modal(AppState *state, const UiHit *hit);
bool app_click_prefs(AppState *state, const UiHit *hit);
bool app_click_composer(AppState *state, const UiHit *hit);
bool app_click_picker(AppState *state, const UiHit *hit);
bool app_click_message(AppState *state, const UiHit *hit);
bool app_click_media(AppState *state, const UiHit *hit);
bool app_click_thread(AppState *state, const UiHit *hit);
bool app_click_thread_composer(AppState *state, const UiHit *hit);
bool app_click_call(AppState *state, const UiHit *hit);
bool app_click_huddle(AppState *state, const UiHit *hit);
bool app_click_productivity(AppState *state, const UiHit *hit);

#endif
