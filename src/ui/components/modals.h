#ifndef CLACK_UI_COMPONENTS_MODALS_H
#define CLACK_UI_COMPONENTS_MODALS_H

#include "core/arena.h"
#include "ui/app.h"

#define MODAL_BACKDROP_ID "ModalBackdrop"
#define MODAL_PANEL_ID    "ModalPanel"
#define MODAL_SUBMIT_ID   "ModalSubmit"
#define MODAL_CANCEL_ID   "ModalCancel"
#define MODAL_ALT_ID      "ModalAlt"           // Sign-in: switch to "create account" and back.
#define MODAL_SIGN_OUT_ID "ModalSignOut"
#define MODAL_AVATAR_PICK_ID   "ModalAvatarPick"
#define MODAL_AVATAR_REMOVE_ID "ModalAvatarRemove"

// The open dialog (create channel, invite, add emote, sign in, profile),
// floating above everything.
// Must be declared inside the full-window root element.
void modals_layout(const AppState *state, Arena *frame);

#endif
