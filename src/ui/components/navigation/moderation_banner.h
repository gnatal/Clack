#ifndef CLACK_UI_COMPONENTS_MODERATION_BANNER_H
#define CLACK_UI_COMPONENTS_MODERATION_BANNER_H

#include "core/arena.h"
#include "ui/app/app.h"

#define MODERATION_BANNER_ID "ModerationWarningBanner"

void moderation_banner_layout(const AppState *state, Arena *frame);

#endif
