#ifndef CLACK_UI_COMPONENTS_CHANNEL_HEADER_H
#define CLACK_UI_COMPONENTS_CHANNEL_HEADER_H

#include "core/arena.h"
#include "ui/app.h"

#define CHANNEL_HEADER_INVITE_ID    "InviteButton"
#define CHANNEL_HEADER_CALL_ID      "CallVoiceButton"
#define CHANNEL_HEADER_VIDEO_ID     "CallVideoButton"
#define CHANNEL_HEADER_DEVICES_ID   "CallDevicesHeaderButton"
#define CHANNEL_HEADER_TRUST_KEY_ID "E2eeTrustKeyButton"
#define CHANNEL_HEADER_SEARCH_ID    "SearchButton"    // Part 10: Ctrl/Cmd+F.
#define CHANNEL_HEADER_MEMBERS_ID   "MembersButton"   // Part 10: leave / remove.
#define CHANNEL_HEADER_PINS_ID      "PinsButton"      // Part 14A: pin count; toggles the panel.
#define CHANNEL_HEADER_HUDDLE_ID    "HuddleButton"    // Part 19: drop-in channel huddle toggle.

// Top of the chat pane: channel name, member count, action buttons.
void channel_header_layout(const AppState *state, Arena *frame);
// Slim wrapped status notice strip beneath the header (when state->notice is non-empty).
void channel_header_notice_layout(const AppState *state);
// Unmistakable TOFU warning banner when a DM peer's Ed25519 identity key changes.
void channel_header_e2ee_banner_layout(const AppState *state, Arena *frame);

#endif
