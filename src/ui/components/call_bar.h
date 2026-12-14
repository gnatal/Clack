#ifndef CLACK_UI_COMPONENTS_CALL_BAR_H
#define CLACK_UI_COMPONENTS_CALL_BAR_H

#include "core/arena.h"
#include "ui/app.h"

#define CALL_BAR_ACCEPT_ID       "CallAccept"
#define CALL_BAR_ACCEPT_VIDEO_ID "CallAcceptVideo"
#define CALL_BAR_DECLINE_ID      "CallDecline"
#define CALL_BAR_MUTE_ID         "CallMute"
#define CALL_BAR_CAM_ID          "CallCamera"
#define CALL_BAR_SCREEN_ID       "CallScreen"
#define CALL_BAR_BLUR_ID         "CallBlur"
#define CALL_BAR_RELAY_ID        "CallRelay"
#define CALL_BAR_DEVICES_ID      "CallDevices"
#define CALL_BAR_HANGUP_ID       "CallHangup"
// Part 19: Group Huddle controls.
#define HUDDLE_BAR_MUTE_ID       "HuddleMute"
#define HUDDLE_BAR_VIDEO_ID      "HuddleVideo"
#define HUDDLE_BAR_SCREEN_ID     "HuddleScreen"
#define HUDDLE_BAR_RECORD_ID     "HuddleRecord"
#define HUDDLE_BAR_BLUR_ID       "HuddleBlur"
#define HUDDLE_BAR_CAPTIONS_ID   "HuddleCaptions"
#define HUDDLE_BAR_THREAD_ID     "HuddleThread"
#define HUDDLE_BAR_LEAVE_ID      "HuddleLeave"
#define HUDDLE_BAR_CLEAR_ANN_ID  "HuddleClearAnn"

// Top of the chat pane (below channel header): incoming call banner,
// outgoing ring status, or active call video grid + controls bar.
void call_bar_layout(const AppState *state, Arena *frame);

#endif
