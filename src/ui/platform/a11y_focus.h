#ifndef CLACK_UI_A11Y_FOCUS_H
#define CLACK_UI_A11Y_FOCUS_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "clay.h"
#include "ui/app/app.h"
#include "ui/render/text.h"

typedef struct A11yFocus A11yFocus;

ErrCode a11y_focus_create(SDL_Window *window, A11yFocus **out_focus);
void a11y_focus_destroy(A11yFocus **focus);

void a11y_focus_after_render(A11yFocus *focus, AppState *state, SDL_Renderer *renderer, UiText *text,
                             Clay_RenderCommandArray commands, float window_w, float window_h);

bool a11y_focus_handle_key(A11yFocus *focus, AppState *state, const SDL_KeyboardEvent *key);
bool a11y_focus_swallows_text(A11yFocus *focus, const SDL_TextInputEvent *text);
void a11y_focus_on_pointer(A11yFocus *focus);
void a11y_focus_poll_screen_reader(A11yFocus *focus, AppState *state);

#endif
