#ifndef CLACK_MEDIA_SCREEN_CAPTURE_H
#define CLACK_MEDIA_SCREEN_CAPTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Native screen & window capture abstraction (Part 19).
// Backends:
//   * macOS   : CoreGraphics / ScreenCaptureKit (screen_capture_macos.m)
//   * Linux   : PipeWire / XDG Desktop Portal   (screen_capture_linux.c)
//   * Windows : DXGI Desktop Duplication / GDI  (screen_capture_win32.c)
//
// Security: never captures silently — callers must check permission and display
// an unmistakable screen-sharing indicator whenever an instance is open.

#define SCREEN_MAX_SOURCES      16u
#define SCREEN_SOURCE_NAME_MAX  96u

typedef struct {
    uint64_t id;
    bool is_window;
    uint32_t width;
    uint32_t height;
    char name[SCREEN_SOURCE_NAME_MAX];
} ScreenSource;

typedef struct ScreenCapture ScreenCapture;

// Returns true if the OS currently grants screen recording permission.
bool screen_capture_has_permission(void);

// Triggers the OS screen recording permission prompt if not yet granted.
// Returns true if permission is immediately granted, false if user approval/restart is needed.
bool screen_capture_request_permission(void);

// Enumerates shareable displays and top-level windows.
ErrCode screen_capture_list_sources(ScreenSource *out_sources, uint32_t max_count,
                                    uint32_t *out_count);

// Opens a capture handle scaled to target_w x target_h (even dimensions, <= CALL_VIDEO_MAX_W/H).
ErrCode screen_capture_open(uint64_t source_id, bool is_window, uint32_t target_w,
                            uint32_t target_h, ScreenCapture **out_cap);

// Captures one frame into caller's I420 buffer. Returns ERR_UNAVAILABLE if
// permission is denied or the source closed.
ErrCode screen_capture_grab_i420(ScreenCapture *cap, uint8_t *out_i420, size_t out_cap,
                                 uint32_t *out_w, uint32_t *out_h);

void screen_capture_close(ScreenCapture **cap);

#endif
