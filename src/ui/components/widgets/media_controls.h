#ifndef CLACK_UI_COMPONENTS_MEDIA_CONTROLS_H
#define CLACK_UI_COMPONENTS_MEDIA_CONTROLS_H

#include "clay.h"
#include "core/arena.h"
#include "ui/app/app.h"

typedef struct {
    Clay_ElementId play;
    Clay_ElementId scrub;
} MediaControlsIds;

bool media_controls_is_running(const AppState *state, const Attachment *att);

void media_controls_layout(const AppState *state, const Attachment *att, const MediaControlsIds *ids,
                           StrSlice status, float button_diameter, Arena *frame);

void media_controls_play_disc(float diameter, bool is_hovered, Arena *frame);

#endif
