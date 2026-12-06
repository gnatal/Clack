#ifndef CLACK_UI_HIT_H
#define CLACK_UI_HIT_H

#include <stdint.h>

// What a mouse click landed on, resolved from the last Clay layout by
// ui_hit_test() and handled by app_handle_click(). Keeps app.c free of Clay
// element ids and view.c free of state changes.
typedef enum {
    UI_HIT_NONE,
    UI_HIT_CHANNEL,         // index = position in the sidebar (Directory order).
    UI_HIT_NEW_CHANNEL,
    UI_HIT_INVITE,
    UI_HIT_MODAL_SUBMIT,
    UI_HIT_MODAL_CANCEL,
    UI_HIT_MODAL_BACKDROP,  // Outside the dialog: dismisses it.
    UI_HIT_MODAL_PANEL,     // Inside the dialog but on nothing clickable.
    UI_HIT_ATTACH,          // The composer's attach button.
    UI_HIT_MEDIA_PLAY,      // index = feed window row; play / pause.
    UI_HIT_MEDIA_SCRUB,     // index = row; fraction = position along the bar.
    UI_HIT_MEDIA_SAVE,      // index = row.
} UiHitKind;

typedef struct {
    UiHitKind kind;
    uint32_t index;
    float fraction;  // 0..1 across the element (UI_HIT_MEDIA_SCRUB).
} UiHit;

#endif
