// Windows screen capture backend (Part 19: DXGI Desktop Duplication / GDI).

#include "media/screen_capture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include <libswscale/swscale.h>

#include "media/call_video.h"

struct ScreenCapture {
    uint32_t target_w;
    uint32_t target_h;
    struct SwsContext *sws;
    uint32_t src_w;
    uint32_t src_h;
    uint8_t *bgra_buf;
};

bool screen_capture_has_permission(void) {
    return true;
}

bool screen_capture_request_permission(void) {
    return true;
}

ErrCode screen_capture_list_sources(ScreenSource *out_sources, uint32_t max_count,
                                    uint32_t *out_count) {
    if (out_sources == NULL || out_count == NULL || max_count == 0) {
        return ERR_INVALID_ARG;
    }
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    memset(&out_sources[0], 0, sizeof(out_sources[0]));
    out_sources[0].id = 1u;
    out_sources[0].is_window = false;
    out_sources[0].width = (w > 0) ? (uint32_t)w : 1920u;
    out_sources[0].height = (h > 0) ? (uint32_t)h : 1080u;
    snprintf(out_sources[0].name, sizeof(out_sources[0].name), "Primary Display (%ux%u)",
             (unsigned)out_sources[0].width, (unsigned)out_sources[0].height);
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
    int w = GetSystemMetrics(SM_CXSCREEN);
    int h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        return ERR_UNAVAILABLE;
    }
    ScreenCapture *cap = calloc(1u, sizeof(*cap));
    if (cap == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    cap->src_w = (uint32_t)w;
    cap->src_h = (uint32_t)h;
    cap->target_w = target_w;
    cap->target_h = target_h;
    cap->bgra_buf = malloc((size_t)cap->src_w * (size_t)cap->src_h * 4u);
    cap->sws = sws_getContext((int)cap->src_w, (int)cap->src_h, AV_PIX_FMT_BGRA,
                              (int)target_w, (int)target_h, AV_PIX_FMT_YUV420P,
                              SWS_FAST_BILINEAR, NULL, NULL, NULL);
    if (cap->bgra_buf == NULL || cap->sws == NULL) {
        screen_capture_close(&cap);
        return ERR_OUT_OF_MEMORY;
    }
    *out_cap = cap;
    return ERR_OK;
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
    HDC screen_dc = GetDC(NULL);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    HBITMAP bmp = CreateCompatibleBitmap(screen_dc, (int)cap->src_w, (int)cap->src_h);
    HGDIOBJ old = SelectObject(mem_dc, bmp);
    BitBlt(mem_dc, 0, 0, (int)cap->src_w, (int)cap->src_h, screen_dc, 0, 0, SRCCOPY);

    BITMAPINFOHEADER bi = {0};
    bi.biSize = sizeof(bi);
    bi.biWidth = (LONG)cap->src_w;
    bi.biHeight = -(LONG)cap->src_h;  // Top-down BGRA.
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    GetDIBits(mem_dc, bmp, 0, cap->src_h, cap->bgra_buf, (BITMAPINFO *)&bi, DIB_RGB_COLORS);

    SelectObject(mem_dc, old);
    DeleteObject(bmp);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);

    const uint8_t *src_slices[1] = {cap->bgra_buf};
    int src_strides[1] = {(int)(cap->src_w * 4u)};
    uint8_t *dst_slices[3] = {out_i420, &out_i420[y_size], &out_i420[y_size + uv_size]};
    int dst_strides[3] = {(int)cap->target_w, (int)(cap->target_w / 2u), (int)(cap->target_w / 2u)};
    sws_scale(cap->sws, src_slices, src_strides, 0, (int)cap->src_h, dst_slices, dst_strides);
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
    free((*cap)->bgra_buf);
    free(*cap);
    *cap = NULL;
}
