#ifndef CLACK_UI_COMPONENTS_MODALS_H
#define CLACK_UI_COMPONENTS_MODALS_H

#include "core/arena.h"
#include "ui/app.h"

#define MODAL_BACKDROP_ID "ModalBackdrop"
#define MODAL_PANEL_ID    "ModalPanel"
#define MODAL_SUBMIT_ID   "ModalSubmit"
#define MODAL_CANCEL_ID   "ModalCancel"
#define MODAL_CLOSE_ID    "ModalClose"         // The X in the corner.
#define MODAL_ALT_ID      "ModalAlt"           // Unused since the welcome screen (v6); kept for hit ids.
#define MODAL_SIGN_OUT_ID "ModalSignOut"
#define MODAL_AVATAR_PICK_ID   "ModalAvatarPick"
#define MODAL_AVATAR_REMOVE_ID "ModalAvatarRemove"
#define MODAL_CALL_MIC_ID      "ModalCallMic"
#define MODAL_CALL_SPEAKER_ID  "ModalCallSpeaker"
#define MODAL_CALL_CAMERA_ID   "ModalCallCamera"
#define MODAL_CALL_RELAY_ID    "ModalCallRelay"

// The open dialog (create channel, invite, new message, add emote, profile),
// floating above everything. Signing in is not a dialog: see welcome.h.
// Must be declared inside the full-window root element.
void modals_layout(const AppState *state, Arena *frame);

#endif
