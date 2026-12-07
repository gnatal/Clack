#ifndef CLACK_UI_COMPONENTS_MEDIA_VIEWER_H
#define CLACK_UI_COMPONENTS_MEDIA_VIEWER_H

#include "core/arena.h"
#include "ui/app.h"

// The full-window viewer for a picture or video (AppState.viewer): the file
// name, full screen / save / close buttons, the picture fitted to the
// window, and player controls for videos. Clicking the dark area around the
// picture closes it. Floats above everything, dialogs included.
#define VIEWER_BACKDROP_ID   "ViewerBackdrop"
#define VIEWER_CHROME_ID     "ViewerChrome"      // Top bar: clicks there do nothing.
#define VIEWER_CONTROLS_ID   "ViewerControls"    // Player bar: likewise.
#define VIEWER_PICTURE_ID    "ViewerPicture"     // Videos: play / pause.
#define VIEWER_PLAY_ID       "ViewerPlay"
#define VIEWER_SCRUB_ID      "ViewerScrub"
#define VIEWER_CLOSE_ID      "ViewerClose"
#define VIEWER_FULLSCREEN_ID "ViewerFullscreen"
#define VIEWER_SAVE_ID       "ViewerSave"

// Must be declared inside the full-window root element.
void media_viewer_layout(const AppState *state, Arena *frame);

#endif
