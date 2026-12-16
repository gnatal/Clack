#ifndef CLACK_UI_OS_NOTIFY_H
#define CLACK_UI_OS_NOTIFY_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Part 15: the operating system side of notifications. One per window
// (owned by workspaces.c, borrowed by every AppState):
//   * banners: macOS `osascript`, Linux `notify-send`, launched with
//     posix_spawn and an argv array (never a shell, so message text can
//     never become a command); Windows: a notification-area balloon that
//     Windows 10/11 shows as a toast (Shell_NotifyIconW, Part 17);
//   * the Dock badge (macOS) and attention request (all: taskbar flash);
//   * a tray icon (SDL3) with Show, Do Not Disturb and Quit;
//   * a short synthesized alert sound (no audio files to ship or parse);
//   * how long the whole system has been idle, where the OS tells us.
// Everything is best effort: a missing helper or tray just does nothing.

typedef struct OsNotify OsNotify;

typedef enum {
    OS_NOTIFY_ACTION_NONE,
    OS_NOTIFY_ACTION_SHOW,         // Tray: bring the window forward.
    OS_NOTIFY_ACTION_TOGGLE_DND,   // Tray: snooze notifications for an hour / resume.
    OS_NOTIFY_ACTION_QUIT,
    OS_NOTIFY_ACTION_OPEN_TARGET,  // Part 20: notification banner clicked -> jump to message.
} OsNotifyAction;

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
} OsNotifyTarget;

// Called from tray callbacks so a sleeping event loop wakes up to poll.
typedef void (*OsNotifyWakeFn)(void *userdata);

ErrCode os_notify_create(SDL_Window *window, OsNotifyWakeFn wake_fn, void *wake_userdata, OsNotify **out);
void os_notify_destroy(OsNotify **notify);

// Title and body are UTF-8; control characters are dropped and both are
// shortened. At most one banner per second (the rest are coalesced away).
void os_notify_banner(OsNotify *notify, StrSlice title, StrSlice body);
// Part 20: banner with click-to-message target routing.
void os_notify_banner_for(OsNotify *notify, StrSlice title, StrSlice body, OsNotifyTarget target);
// Records a clicked notification target and wakes the event loop.
void os_notify_on_target_clicked(OsNotify *notify, OsNotifyTarget target);
// Retrieves and clears the clicked target when OS_NOTIFY_ACTION_OPEN_TARGET fires.
bool os_notify_take_target(OsNotify *notify, OsNotifyTarget *out_target);
void os_notify_sound(OsNotify *notify);
// Bounces the Dock icon / flashes the taskbar entry until focused.
void os_notify_attention(OsNotify *notify);
// 0 clears the badge. Also updates the tray tooltip.
void os_notify_set_badge(OsNotify *notify, uint32_t count);
void os_notify_set_dnd(OsNotify *notify, bool is_dnd);
// Reaps finished helper processes; returns the next tray action.
OsNotifyAction os_notify_poll(OsNotify *notify);
// Milliseconds since the last keyboard/mouse input anywhere; -1 when the
// platform does not say (see platform/plat_idle.h). May take a D-Bus round
// trip on Linux: call it rarely.
int64_t os_notify_system_idle_ms(void);

#endif
