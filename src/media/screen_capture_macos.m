// macOS screen & window capture backend (Part 19: ScreenCaptureKit).
// Uses CGPreflightScreenCaptureAccess / CGRequestScreenCaptureAccess for OS
// permission consent and ScreenCaptureKit (SCScreenshotManager) to capture
// display or window frames on macOS 14–27 without deprecated CGDisplayCreateImage.

#import <ApplicationServices/ApplicationServices.h>
#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include "media/screen_capture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libswscale/swscale.h>

#include "media/call_video.h"

struct ScreenCapture {
    uint64_t source_id;
    bool is_window;
    uint32_t target_w;
    uint32_t target_h;
    struct SwsContext *sws;
    uint32_t sws_src_w;
    uint32_t sws_src_h;
};

bool screen_capture_has_permission(void) {
    return CGPreflightScreenCaptureAccess();
}

bool screen_capture_request_permission(void) {
    if (CGPreflightScreenCaptureAccess()) {
        return true;
    }
    return CGRequestScreenCaptureAccess();
}

ErrCode screen_capture_list_sources(ScreenSource *out_sources, uint32_t max_count,
                                    uint32_t *out_count) {
    if (out_sources == NULL || out_count == NULL || max_count == 0) {
        return ERR_INVALID_ARG;
    }
    *out_count = 0;

    CGDirectDisplayID displays[SCREEN_MAX_SOURCES];
    uint32_t disp_count = 0;
    if (CGGetActiveDisplayList(SCREEN_MAX_SOURCES, displays, &disp_count) == kCGErrorSuccess) {
        for (uint32_t i = 0; i < disp_count && *out_count < max_count; i++) {
            CGRect bounds = CGDisplayBounds(displays[i]);
            ScreenSource *dst = &out_sources[*out_count];
            memset(dst, 0, sizeof(*dst));
            dst->id = (uint64_t)displays[i];
            dst->is_window = false;
            dst->width = (uint32_t)bounds.size.width;
            dst->height = (uint32_t)bounds.size.height;
            snprintf(dst->name, sizeof(dst->name), "Display %u (%ux%u)",
                     (unsigned)(i + 1u), (unsigned)dst->width, (unsigned)dst->height);
            (*out_count)++;
        }
    }
    return ERR_OK;
}

ErrCode screen_capture_open(uint64_t source_id, bool is_window, uint32_t target_w,
                            uint32_t target_h, ScreenCapture **out_cap) {
    if (out_cap == NULL || target_w < 16u || target_h < 16u ||
        target_w > CALL_VIDEO_MAX_W || target_h > CALL_VIDEO_MAX_H ||
        (target_w & 1u) != 0 || (target_h & 1u) != 0) {
        return ERR_INVALID_ARG;
    }
    if (!screen_capture_has_permission()) {
        return ERR_UNAVAILABLE;
    }
    ScreenCapture *cap = calloc(1u, sizeof(*cap));
    if (cap == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    cap->source_id = (source_id != 0) ? source_id : (uint64_t)CGMainDisplayID();
    cap->is_window = is_window;
    cap->target_w = target_w;
    cap->target_h = target_h;
    *out_cap = cap;
    return ERR_OK;
}

static CGImageRef grab_cgimage_sck(uint64_t display_id, uint32_t target_w, uint32_t target_h) {
    @autoreleasepool {
        __block CGImageRef result = NULL;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);

        [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                   onScreenWindowsOnly:YES
                                                     completionHandler:^(SCShareableContent *content, NSError *err) {
            if (err != nil || content == nil || content.displays.count == 0) {
                dispatch_semaphore_signal(sem);
                return;
            }
            SCDisplay *chosen = content.displays.firstObject;
            for (SCDisplay *d in content.displays) {
                if ((uint64_t)d.displayID == display_id) {
                    chosen = d;
                    break;
                }
            }
            SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:chosen
                                                              excludingWindows:@[]];
            SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
            cfg.width = (size_t)target_w;
            cfg.height = (size_t)target_h;
            cfg.pixelFormat = kCVPixelFormatType_32BGRA;
            cfg.showsCursor = YES;

            [SCScreenshotManager captureImageWithFilter:filter
                                          configuration:cfg
                                      completionHandler:^(CGImageRef img, NSError *cap_err) {
                if (cap_err == nil && img != NULL) {
                    result = CGImageRetain(img);
                }
                dispatch_semaphore_signal(sem);
            }];
            [cfg release];
            [filter release];
        }];

        dispatch_time_t timeout = dispatch_time(DISPATCH_TIME_NOW, (int64_t)(250 * NSEC_PER_MSEC));
        if (dispatch_semaphore_wait(sem, timeout) != 0) {
            dispatch_release(sem);
            return NULL;
        }
        dispatch_release(sem);
        return result;
    }
}

ErrCode screen_capture_grab_i420(ScreenCapture *cap, uint8_t *out_i420, size_t out_cap,
                                 uint32_t *out_w, uint32_t *out_h) {
    if (cap == NULL || out_i420 == NULL || out_w == NULL || out_h == NULL) {
        return ERR_INVALID_ARG;
    }
    size_t y_size = (size_t)cap->target_w * (size_t)cap->target_h;
    size_t uv_size = y_size / 4u;
    if (out_cap < y_size + uv_size * 2u) {
        return ERR_BUFFER_TOO_SMALL;
    }

    CGImageRef img = grab_cgimage_sck(cap->source_id, cap->target_w, cap->target_h);
    if (img == NULL) {
        return ERR_UNAVAILABLE;
    }

    size_t src_w = CGImageGetWidth(img);
    size_t src_h = CGImageGetHeight(img);
    size_t stride = CGImageGetBytesPerRow(img);
    CFDataRef data = CGDataProviderCopyData(CGImageGetDataProvider(img));
    if (data == NULL || src_w == 0 || src_h == 0 || src_w > 8192u || src_h > 8192u) {
        if (data != NULL) {
            CFRelease(data);
        }
        CGImageRelease(img);
        return ERR_UNAVAILABLE;
    }

    if (cap->sws == NULL || cap->sws_src_w != (uint32_t)src_w || cap->sws_src_h != (uint32_t)src_h) {
        if (cap->sws != NULL) {
            sws_freeContext(cap->sws);
        }
        cap->sws = sws_getContext((int)src_w, (int)src_h, AV_PIX_FMT_BGRA,
                                  (int)cap->target_w, (int)cap->target_h, AV_PIX_FMT_YUV420P,
                                  SWS_FAST_BILINEAR, NULL, NULL, NULL);
        cap->sws_src_w = (uint32_t)src_w;
        cap->sws_src_h = (uint32_t)src_h;
    }
    if (cap->sws == NULL) {
        CFRelease(data);
        CGImageRelease(img);
        return ERR_OUT_OF_MEMORY;
    }

    const uint8_t *src_slices[1] = {CFDataGetBytePtr(data)};
    int src_strides[1] = {(int)stride};
    uint8_t *dst_slices[3] = {out_i420, &out_i420[y_size], &out_i420[y_size + uv_size]};
    int dst_strides[3] = {(int)cap->target_w, (int)(cap->target_w / 2u), (int)(cap->target_w / 2u)};
    sws_scale(cap->sws, src_slices, src_strides, 0, (int)src_h, dst_slices, dst_strides);

    CFRelease(data);
    CGImageRelease(img);
    *out_w = cap->target_w;
    *out_h = cap->target_h;
    return ERR_OK;
}

void screen_capture_close(ScreenCapture **cap) {
    if (cap == NULL || *cap == NULL) {
        return;
    }
    if ((*cap)->sws != NULL) {
        sws_freeContext((*cap)->sws);
    }
    free(*cap);
    *cap = NULL;
}
