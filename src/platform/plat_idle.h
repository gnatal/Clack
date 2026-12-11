#ifndef CLACK_PLATFORM_PLAT_IDLE_H
#define CLACK_PLATFORM_PLAT_IDLE_H

// How long the whole desktop has had no keyboard or mouse input (Part 17),
// so a person typing in another app is not marked Away.
//
//   macOS   CGEventSourceSecondsSinceLastEventType
//   Windows GetLastInputInfo
//   Linux   D-Bus: GNOME's org.gnome.Mutter.IdleMonitor, then the
//           freedesktop org.freedesktop.ScreenSaver (KDE and others); both
//           work on Wayland and X11. Then X11's MIT-SCREEN-SAVER extension,
//           loaded at run time so the client never requires X11 libraries.
//
// May block for up to ~250 ms on Linux (a D-Bus round trip), so call it
// rarely: the client asks only when its own idle timer has already expired.

#include <stdint.h>

// Milliseconds since the last input anywhere; -1 when the OS does not say.
int64_t plat_idle_ms(void);

#endif
