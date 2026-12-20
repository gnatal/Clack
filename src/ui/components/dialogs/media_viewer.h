#ifndef CLACK_UI_COMPONENTS_MEDIA_VIEWER_H
#define CLACK_UI_COMPONENTS_MEDIA_VIEWER_H

#include "core/arena.h"
#include "ui/app/app.h"

#define VIEWER_BACKDROP_ID   "ViewerBackdrop"
#define VIEWER_CHROME_ID     "ViewerChrome"
#define VIEWER_CONTROLS_ID   "ViewerControls"
#define VIEWER_PICTURE_ID    "ViewerPicture"
#define VIEWER_PLAY_ID       "ViewerPlay"
#define VIEWER_SCRUB_ID      "ViewerScrub"
#define VIEWER_CLOSE_ID      "ViewerClose"
#define VIEWER_FULLSCREEN_ID "ViewerFullscreen"
#define VIEWER_SAVE_ID       "ViewerSave"

void media_viewer_layout(const AppState *state, Arena *frame);

#endif
