#ifndef CLACK_UI_COMPONENTS_CACHE_REPLACED_BANNER_H
#define CLACK_UI_COMPONENTS_CACHE_REPLACED_BANNER_H

#include "core/arena.h"
#include "ui/app/app.h"

#define CACHE_REPLACED_BANNER_ID  "CacheReplacedBanner"
#define CACHE_REPLACED_DISMISS_ID "CacheReplacedDismiss"

void cache_replaced_banner_layout(const AppState *state, Arena *frame);

#endif
