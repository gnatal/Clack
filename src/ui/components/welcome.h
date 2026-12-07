#ifndef CLACK_UI_COMPONENTS_WELCOME_H
#define CLACK_UI_COMPONENTS_WELCOME_H

#include "core/arena.h"
#include "ui/app.h"

// The links that switch the form (index = AuthMode): "Create an account",
// "Forgot password?", "Sign in".
#define WELCOME_MODE_ID "WelcomeMode"

// The screen Clack opens on when no account is signed in: what Clack is on
// the left (wide windows only), and the sign-in / create-account / reset
// form on the right. It replaces the whole window: nothing of an account's
// local history is drawn until the hub has accepted the sign-in.
// Its card, fields and main button reuse the dialog ids (modals.h), so the
// usual dialog keyboard and click handling applies.
void welcome_layout(const AppState *state, Arena *frame);

#endif
