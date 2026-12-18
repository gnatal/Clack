#ifndef CLACK_UI_COMPONENTS_CHANNEL_HEADER_H
#define CLACK_UI_COMPONENTS_CHANNEL_HEADER_H

#include "core/arena.h"
#include "ui/app.h"

#define CHANNEL_HEADER_INVITE_ID    "InviteButton"
#define CHANNEL_HEADER_CALL_ID      "CallVoiceButton"
#define CHANNEL_HEADER_VIDEO_ID     "CallVideoButton"
#define CHANNEL_HEADER_DEVICES_ID   "CallDevicesHeaderButton"
#define CHANNEL_HEADER_TRUST_KEY_ID "E2eeTrustKeyButton"
#define CHANNEL_HEADER_SEARCH_ID    "SearchButton"
#define CHANNEL_HEADER_MEMBERS_ID   "MembersButton"
#define CHANNEL_HEADER_PINS_ID      "PinsButton"
#define CHANNEL_HEADER_HUDDLE_ID    "HuddleButton"

void channel_header_layout(const AppState *state, Arena *frame);
void channel_header_notice_layout(const AppState *state);
void channel_header_e2ee_banner_layout(const AppState *state, Arena *frame);

#endif
