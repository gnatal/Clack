#include <stdlib.h>
#include <string.h>

#include "media/screen_frame.h"
#include "test_util.h"

#define DST_W     640u
#define DST_H     360u
#define DST_BYTES ((size_t)DST_W * DST_H * 3u / 2u)

static uint8_t *new_pixels(size_t bytes, uint8_t value) {
    uint8_t *pixels = malloc(bytes);
    CHECK(pixels != NULL);
    if (pixels != NULL) {
        memset(pixels, value, bytes);
    }
    return pixels;
}

static ScreenFrame frame_of(const uint8_t *pixels, size_t len, uint32_t w, uint32_t h, int32_t stride) {
    return (ScreenFrame){.pixels = {pixels, len}, .format = SCREEN_PIXEL_BGRX, .width = w, .height = h,
                         .stride = stride, .crop = {.w = w, .h = h}};
}

static void test_bad_frames_are_refused(void) {
    uint8_t pixels[64u * 64u * 4u] = {0};
    const ScreenFrame good = frame_of(pixels, sizeof(pixels), 64u, 64u, 256);
    CHECK(screen_frame_check(&good) == ERR_OK);
    CHECK(screen_frame_check(NULL) == ERR_INVALID_ARG);

    ScreenFrame bad = good;
    bad.pixels.len--;
    CHECK(screen_frame_check(&bad) == ERR_BUFFER_TOO_SMALL);
    bad = good;
    bad.stride = 255;
    CHECK(screen_frame_check(&bad) == ERR_MALFORMED_PACKET);
    bad.stride = -256;
    CHECK(screen_frame_check(&bad) == ERR_MALFORMED_PACKET);
    bad.stride = INT32_MAX;
    CHECK(screen_frame_check(&bad) == ERR_BUFFER_TOO_SMALL);
    bad = good;
    bad.width = SCREEN_FRAME_MAX_DIM + 1u;
    CHECK(screen_frame_check(&bad) == ERR_TOO_LARGE);
    bad = good;
    bad.height = 0u;
    CHECK(screen_frame_check(&bad) == ERR_MALFORMED_PACKET);
    bad = good;
    bad.crop = (ScreenRect){.x = 40u, .w = 25u, .h = 64u};
    CHECK(screen_frame_check(&bad) == ERR_MALFORMED_PACKET);
    bad.crop = (ScreenRect){.y = UINT32_MAX, .w = 64u, .h = 2u};
    CHECK(screen_frame_check(&bad) == ERR_MALFORMED_PACKET);
    bad.crop = (ScreenRect){.w = 0u, .h = 64u};
    CHECK(screen_frame_check(&bad) == ERR_MALFORMED_PACKET);
}

static void test_last_row_may_omit_padding(void) {
    uint8_t pixels[300u * 9u + 256u] = {0};
    ScreenFrame frame = frame_of(pixels, sizeof(pixels), 64u, 10u, 300);
    CHECK(screen_frame_check(&frame) == ERR_OK);
    frame.pixels.len--;
    CHECK(screen_frame_check(&frame) == ERR_BUFFER_TOO_SMALL);
}

static void test_fit_keeps_the_shape(void) {
    ScreenRect fit = screen_frame_fit(1920u, 1080u, DST_W, DST_H);
    CHECK(fit.x == 0u && fit.y == 0u && fit.w == DST_W && fit.h == DST_H);
    fit = screen_frame_fit(3440u, 1440u, DST_W, DST_H);
    CHECK(fit.x == 0u && fit.w == DST_W && fit.h == 266u && fit.y == 46u);
    fit = screen_frame_fit(1000u, 1000u, DST_W, DST_H);
    CHECK(fit.y == 0u && fit.h == DST_H && fit.w == 360u && fit.x == 128u);
    fit = screen_frame_fit(2u, 8192u, DST_W, DST_H);
    CHECK(fit.w == 2u && fit.h == DST_H && fit.x + fit.w <= DST_W);
}

static void test_white_square_gets_black_bars(void) {
    uint8_t *out = new_pixels(DST_BYTES, 0x55u);
    uint8_t *pixels = new_pixels(100u * 100u * 4u, 0xFFu);
    if (out != NULL && pixels != NULL) {
        ScreenFrame frame = frame_of(pixels, 100u * 100u * 4u, 100u, 100u, 400);
        CHECK(screen_frame_to_i420(&frame, DST_W, DST_H, out, DST_BYTES - 1u) == ERR_BUFFER_TOO_SMALL);
        CHECK(screen_frame_to_i420(&frame, DST_W, DST_H, out, DST_BYTES) == ERR_OK);
        size_t middle = (size_t)(DST_H / 2u) * DST_W;
        CHECK(out[middle + DST_W / 2u] > 225u);
        CHECK(out[middle] == 0x10u && out[middle + DST_W - 1u] == 0x10u);
        CHECK(out[(size_t)DST_W * DST_H] == 0x80u && out[DST_BYTES - 1u] == 0x80u);
    }
    free(pixels);
    free(out);
}

static void test_only_the_crop_is_shown(void) {
    uint8_t *out = new_pixels(DST_BYTES, 0u);
    uint8_t *pixels = new_pixels(320u * 200u * 4u, 0u);
    if (out != NULL && pixels != NULL) {
        for (size_t y = 10u; y < 100u; y++) {
            memset(&pixels[(y * 320u + 20u) * 4u], 0xFF, 160u * 4u);
        }
        ScreenFrame frame = frame_of(pixels, 320u * 200u * 4u, 320u, 200u, 1280);
        frame.crop = (ScreenRect){.x = 20u, .y = 10u, .w = 160u, .h = 90u};
        CHECK(screen_frame_to_i420(&frame, DST_W, DST_H, out, DST_BYTES) == ERR_OK);
        CHECK(out[0] > 225u && out[(size_t)DST_W * DST_H - 1u] > 225u);
    }
    free(pixels);
    free(out);
}

static void check_red(ScreenPixelFormat format, uint32_t bpp, uint32_t red_at) {
    uint8_t *out = new_pixels(DST_BYTES, 0u);
    uint8_t *pixels = new_pixels((size_t)64u * 36u * bpp, 0u);
    if (out != NULL && pixels != NULL) {
        for (size_t i = 0; i < 64u * 36u; i++) {
            pixels[i * bpp + red_at] = 0xFFu;
        }
        ScreenFrame frame = frame_of(pixels, (size_t)64u * 36u * bpp, 64u, 36u, (int32_t)(64u * bpp));
        frame.format = format;
        CHECK(screen_frame_to_i420(&frame, DST_W, DST_H, out, DST_BYTES) == ERR_OK);
        size_t cr_middle = (size_t)DST_W * DST_H * 5u / 4u + (size_t)(DST_H / 4u) * (DST_W / 2u) + DST_W / 4u;
        CHECK(out[cr_middle] > 200u);
    }
    free(pixels);
    free(out);
}

static void test_red_is_red_in_every_format(void) {
    check_red(SCREEN_PIXEL_BGRX, 4u, 2u);
    check_red(SCREEN_PIXEL_RGBX, 4u, 0u);
    check_red(SCREEN_PIXEL_BGR, 3u, 2u);
    check_red(SCREEN_PIXEL_RGB, 3u, 0u);
}

int main(void) {
    RUN_TEST(test_bad_frames_are_refused);
    RUN_TEST(test_last_row_may_omit_padding);
    RUN_TEST(test_fit_keeps_the_shape);
    RUN_TEST(test_white_square_gets_black_bars);
    RUN_TEST(test_only_the_crop_is_shown);
    RUN_TEST(test_red_is_red_in_every_format);
    return test_finish("screen_frame");
}
