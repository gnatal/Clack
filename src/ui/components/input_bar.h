#ifndef CLACK_UI_COMPONENTS_INPUT_BAR_H
#define CLACK_UI_COMPONENTS_INPUT_BAR_H

#include "core/arena.h"
#include "ui/app.h"

// Single-line message composer with a caret (drawn as a custom element).
void input_bar_layout(const AppState *state, Arena *frame);

#endif
