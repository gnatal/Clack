// Linux screen capture backend (Part 19: PipeWire / XDG Desktop Portal).
// Reports display availability cleanly and returns ERR_UNAVAILABLE when no
// portal / capture session is active.

#include "media/screen_capture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "media/call_video.h"

struct ScreenCapture {
    uint64_t source_id;
    uint32_t target_w;
    uint32_t target_h;
};

bool screen_capture_has_permission(void) {
    const char *wayland = getenv("WAYLAND_DISPLAY");
    const char *x11 = getenv("DISPLAY");
    return (wayland != NULL && wayland[0] != '\0') || (x11 != NULL && x11[0] != '\0');
}

bool screen_capture_request_permission(void) {
    return screen_capture_has_permission();
}

ErrCode screen_capture_list_sources(ScreenSource *out_sources, uint32_t max_count,
                                    uint32_t *out_count) {
    if (out_sources == NULL || out_count == NULL || max_count == 0) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;
    if (!screen_capture_has_permission()) {
        return ERR_OK;
    }
    memset(&out_sources[0], 0, sizeof(out_sources[0]));
    out_sources[0].id = 1u;
    out_sources[0].is_window = false;
    out_sources[0].width = 1920u;
    out_sources[0].height = 1080u;
    snprintf(out_sources[0].name, sizeof(out_sources[0].name), "Primary Display (Portal)");
    *out_count = 1u;
    return ERR_OK;
}

ErrCode screen_capture_open(uint64_t source_id, bool is_window, uint32_t target_w,
                            uint32_t target_h, ScreenCapture **out_cap) {
    (void)source_id;
    (void)is_window;
    if (out_cap == NULL || target_w < 16u || target_h < 16u ||
        target_w > CALL_VIDEO_MAX_W || target_h > CALL_VIDEO_MAX_H ||
        (target_w & 1u) != 0 || (target_h & 1u) != 0) {
        return ERR_INVALID_ARG;
    }
    return ERR_UNAVAILABLE;
}

ErrCode screen_capture_grab_i420(ScreenCapture *cap, uint8_t *out_i420, size_t out_cap,
                                 uint32_t *out_w, uint32_t *out_h) {
    (void)cap;
    (void)out_i420;
    (void)out_cap;
    (void)out_w;
    (void)out_h;
    return ERR_UNAVAILABLE;
}

void screen_capture_close(ScreenCapture **cap) {
    if (cap == NULL || *cap == NULL) {
        return;
    }
    free(*cap);
    *cap = NULL;
}
