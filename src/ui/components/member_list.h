#ifndef CLACK_UI_COMPONENTS_MEMBER_LIST_H
#define CLACK_UI_COMPONENTS_MEMBER_LIST_H

#include "core/arena.h"
#include "ui/app.h"

// Right pane: members of the active channel, online first. Each row is
// CLAY_IDI(MEMBER_LIST_ROW_ID, Directory user index): clicking it opens the
// direct messages with that person.
#define MEMBER_LIST_ROW_ID "MemberRow"

void member_list_layout(const AppState *state, Arena *frame);

#endif
