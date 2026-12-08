#ifndef CLACK_UI_COMPONENTS_CHANNEL_HEADER_H
#define CLACK_UI_COMPONENTS_CHANNEL_HEADER_H

#include "core/arena.h"
#include "ui/app.h"

#define CHANNEL_HEADER_INVITE_ID    "InviteButton"
#define CHANNEL_HEADER_CALL_ID      "CallVoiceButton"
#define CHANNEL_HEADER_VIDEO_ID     "CallVideoButton"
#define CHANNEL_HEADER_DEVICES_ID   "CallDevicesHeaderButton"
#define CHANNEL_HEADER_TRUST_KEY_ID "E2eeTrustKeyButton"

// Top of the chat pane: channel name, member count, notices, Invite button.
void channel_header_layout(const AppState *state, Arena *frame);
// Unmistakable TOFU warning banner when a DM peer's Ed25519 identity key changes.
void channel_header_e2ee_banner_layout(const AppState *state, Arena *frame);

#endif
