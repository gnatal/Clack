#ifndef CLACK_UI_COMPONENTS_MODALS_H
#define CLACK_UI_COMPONENTS_MODALS_H

#include "core/arena.h"
#include "ui/app.h"

#define MODAL_BACKDROP_ID "ModalBackdrop"
#define MODAL_PANEL_ID    "ModalPanel"
#define MODAL_SUBMIT_ID   "ModalSubmit"
#define MODAL_CANCEL_ID   "ModalCancel"

// The open dialog (create channel / invite), floating above everything.
// Must be declared inside the full-window root element.
void modals_layout(const AppState *state, Arena *frame);

#endif
