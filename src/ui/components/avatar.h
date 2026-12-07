#ifndef CLACK_UI_COMPONENTS_AVATAR_H
#define CLACK_UI_COMPONENTS_AVATAR_H

#include <stdbool.h>

#include "core/arena.h"
#include "ui/app.h"

// A user's avatar as a circle of `size` points: their picture once loaded,
// else the first letter of their @name on a color derived from their id
// (stable, so people stay recognizable while pictures load). `user` may be
// NULL (unknown author). is_large picks the 256 px rendition.
void avatar_view(const AppState *state, const DirUser *user, float size, bool is_large, Arena *frame);

// The picture to show for `user`, or NULL while it is not loaded.
void *avatar_texture(const AppState *state, const DirUser *user, bool is_large);

#endif
