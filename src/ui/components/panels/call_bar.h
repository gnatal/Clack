#ifndef CLACK_UI_COMPONENTS_CALL_BAR_H
#define CLACK_UI_COMPONENTS_CALL_BAR_H

#include "core/arena.h"
#include "ui/app/app.h"

#define CALL_BAR_ACCEPT_ID       "CallAccept"
#define CALL_BAR_ACCEPT_VIDEO_ID "CallAcceptVideo"
#define CALL_BAR_DECLINE_ID      "CallDecline"
#define CALL_BAR_MUTE_ID         "CallMute"
#define CALL_BAR_CAM_ID          "CallCamera"
#define CALL_BAR_SCREEN_ID       "CallScreen"
#define CALL_BAR_DRAW_ID         "CallDraw"
#define CALL_BAR_CLEAR_DRAWINGS_ID "CallClearDrawings"
#define CALL_BAR_SHARED_SCREEN_ID  "CallSharedScreen"
#define CALL_BAR_OWN_SCREEN_ID     "CallOwnScreen"
#define CALL_BAR_BLUR_ID         "CallBlur"
#define CALL_BAR_RELAY_ID        "CallRelay"
#define CALL_BAR_DEVICES_ID      "CallDevices"
#define CALL_BAR_HANGUP_ID       "CallHangup"
#define HUDDLE_BAR_MUTE_ID       "HuddleMute"
#define HUDDLE_BAR_VIDEO_ID      "HuddleVideo"
#define HUDDLE_BAR_SCREEN_ID     "HuddleScreen"
#define HUDDLE_BAR_RECORD_ID     "HuddleRecord"
#define HUDDLE_BAR_BLUR_ID       "HuddleBlur"
#define HUDDLE_BAR_CAPTIONS_ID   "HuddleCaptions"
#define HUDDLE_BAR_CAPTIONS_MODEL_ID "HuddleCaptionsModel"
#define HUDDLE_BAR_THREAD_ID     "HuddleThread"
#define HUDDLE_BAR_SHARED_SCREEN_ID "HuddleSharedScreen"
#define HUDDLE_BAR_LEAVE_ID      "HuddleLeave"

void call_bar_layout(const AppState *state, Arena *frame);

#endif
