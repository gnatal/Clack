#ifndef CLACK_MEDIA_SCREEN_CAPTURE_H
#define CLACK_MEDIA_SCREEN_CAPTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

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

bool screen_capture_has_permission(void);

bool screen_capture_request_permission(void);

ErrCode screen_capture_list_sources(ScreenSource *out_sources, uint32_t max_count,
                                    uint32_t *out_count);

ErrCode screen_capture_open(uint64_t source_id, bool is_window, uint32_t target_w,
                            uint32_t target_h, ScreenCapture **out_cap);

ErrCode screen_capture_grab_i420(ScreenCapture *cap, uint8_t *out_i420, size_t out_cap,
                                 uint32_t *out_w, uint32_t *out_h);

void screen_capture_close(ScreenCapture **cap);

#endif
