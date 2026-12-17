#ifndef CLACK_UI_A11Y_FOCUS_H
#define CLACK_UI_A11Y_FOCUS_H

// Part 22: keyboard focus navigation and the screen-reader feed, for one
// window. Keys:
//   F6 / Shift+F6     next / previous pane (sidebar, feed, composer, side
//                     panel); inside a dialog, its first control.
//   Tab / Shift+Tab   next / previous control while focus mode is on (Tab
//                     from an empty composer turns it on).
//   Enter / Space     press the focused control; a text field takes the
//                     typing cursor and focus mode ends.
//   Escape            leave focus mode (the composer types again).
// A mouse press also ends focus mode, like :focus-visible on the web.

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "clay.h"
#include "ui/app.h"
#include "ui/text.h"

typedef struct A11yFocus A11yFocus;

ErrCode a11y_focus_create(SDL_Window *window, A11yFocus **out_focus);
void a11y_focus_destroy(A11yFocus **focus);

// After the frame is drawn, before present: rebuilds the tree when focus
// mode is on or a screen reader runs, draws the ring, publishes changes.
void a11y_focus_after_render(A11yFocus *focus, AppState *state, SDL_Renderer *renderer, UiText *text,
                             Clay_RenderCommandArray commands, float window_w, float window_h);

// True when the key was consumed.
bool a11y_focus_handle_key(A11yFocus *focus, AppState *state, const SDL_KeyboardEvent *key);
// The Space that pressed a control must not also be typed.
bool a11y_focus_swallows_text(A11yFocus *focus, const SDL_TextInputEvent *text);
void a11y_focus_on_pointer(A11yFocus *focus);
// A press VoiceOver made on one of our elements.
void a11y_focus_poll_screen_reader(A11yFocus *focus, AppState *state);

#endif
