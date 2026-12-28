#ifndef CLACK_UI_COMPONENTS_WELCOME_H
#define CLACK_UI_COMPONENTS_WELCOME_H

#include "core/arena.h"
#include "ui/app/app.h"

#define WELCOME_MODE_ID            "WelcomeMode"
#define WELCOME_KEYCHAIN_NOTICE_ID "WelcomeKeychainNotice"

void welcome_layout(const AppState *state, Arena *frame);

#endif
