#ifndef CLACK_UI_COMPONENTS_MEDIA_CONTROLS_H
#define CLACK_UI_COMPONENTS_MEDIA_CONTROLS_H

#include "clay.h"
#include "core/arena.h"
#include "ui/app.h"

// Player controls shared by the feed's attachment bar and the full-window
// viewer: a round play/pause button, a progress bar that seeks where it is
// clicked, and the time. Read-only on AppState.

typedef struct {
    Clay_ElementId play;   // The play/pause button.
    Clay_ElementId scrub;  // The whole progress bar (hit fraction = seek target).
} MediaControlsIds;

// True while `att` is the attachment playing and it is not paused or over.
bool media_controls_is_running(const AppState *state, const Attachment *att);

// `status` replaces the time while the file is not ready ("Downloading 40%").
void media_controls_layout(const AppState *state, const Attachment *att, const MediaControlsIds *ids,
                           StrSlice status, float button_diameter, Arena *frame);

// A dark disc with a play triangle, centred on a video picture.
void media_controls_play_disc(float diameter, bool is_hovered, Arena *frame);

#endif
