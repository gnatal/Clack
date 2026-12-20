#ifndef CLACK_UI_COMPONENTS_AVATAR_H
#define CLACK_UI_COMPONENTS_AVATAR_H

#include <stdbool.h>

#include "core/arena.h"
#include "ui/app/app.h"

void avatar_view(const AppState *state, const DirUser *user, float size, bool is_large, Arena *frame);

void avatar_hero_view(const AppState *state, const DirUser *user, float size, Arena *frame);

void *avatar_texture(const AppState *state, const DirUser *user, bool is_large);

#endif
