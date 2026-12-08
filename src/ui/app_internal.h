#ifndef CLACK_UI_APP_INTERNAL_H
#define CLACK_UI_APP_INTERNAL_H

// Declarations shared only by the wiring layer (app.c, app_input.c,
// app_media.c, app_emoji.c). Components never include this header, which is
// what keeps the database headers out of them (CLAUDE.md §2).

#include "db/store.h"
#include "ui/app.h"

// Reactions carried by a message page or a reactions-only refresh.
void app_emoji_apply_reactions(AppState *state, const StorePage *page);
// Text as it is shown: bidi controls removed, combining marks capped.
StrSlice app_display_text(StrSlice text, char *buf, size_t cap);
// Part 9: initialize/unlock device E2EE identity from OS keychain or DB backup.
ErrCode app_e2ee_init(AppState *state, const DbSession *session);

#endif
