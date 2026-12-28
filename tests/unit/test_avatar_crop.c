#include <math.h>
#include <stdbool.h>

#include "core/avatar_crop.h"
#include "test_util.h"

static bool is_near(float a, float b) {
    return fabsf(a - b) < 0.01f;
}

static bool rect_is(AvatarCropRect r, float x, float y, float side) {
    return is_near(r.x, x) && is_near(r.y, y) && is_near(r.side, side);
}

static bool rect_is_inside(AvatarCropRect r, uint32_t w, uint32_t h) {
    return r.side > 0.0f && r.x >= 0.0f && r.y >= 0.0f && r.x + r.side <= (float)w + 0.01f &&
           r.y + r.side <= (float)h + 0.01f;
}

static void test_centered_rect(void) {
    CHECK(rect_is(avatar_crop_rect(avatar_crop_centered(), 400, 200), 100.0f, 0.0f, 200.0f));
    CHECK(rect_is(avatar_crop_rect(avatar_crop_centered(), 200, 400), 0.0f, 100.0f, 200.0f));
    AvatarCrop corner = {.zoom = 2.0f, .pan_x = 1.0f, .pan_y = -1.0f};
    CHECK(rect_is(avatar_crop_rect(corner, 400, 200), 300.0f, 0.0f, 100.0f));
}

static void test_pan_follows_the_pointer(void) {
    AvatarCrop crop = avatar_crop_pan_by(avatar_crop_centered(), 400, 200, 0.25f, 0.5f);
    CHECK(rect_is(avatar_crop_rect(crop, 400, 200), 50.0f, 0.0f, 200.0f));
    crop = avatar_crop_pan_by(crop, 400, 200, -10.0f, 0.0f);
    CHECK(rect_is(avatar_crop_rect(crop, 400, 200), 200.0f, 0.0f, 200.0f));
}

static void test_zoom_keeps_the_center(void) {
    AvatarCrop crop = {.zoom = 2.0f, .pan_x = 0.5f, .pan_y = -0.2f};
    AvatarCropRect before = avatar_crop_rect(crop, 400, 300);
    AvatarCropRect after = avatar_crop_rect(avatar_crop_zoom_to(crop, 400, 300, 3.0f), 400, 300);
    CHECK(is_near(before.x + before.side / 2.0f, after.x + after.side / 2.0f));
    CHECK(is_near(before.y + before.side / 2.0f, after.y + after.side / 2.0f));

    AvatarCrop edge = {.zoom = 4.0f, .pan_x = 1.0f, .pan_y = 1.0f};
    AvatarCrop out = avatar_crop_zoom_to(edge, 300, 300, 1.0f);
    CHECK(rect_is(avatar_crop_rect(out, 300, 300), 0.0f, 0.0f, 300.0f));
    CHECK(is_near(out.pan_x, 0.0f) && is_near(out.pan_y, 0.0f));
}

static void test_bad_values_stay_inside(void) {
    const float bad[] = {NAN, INFINITY, -INFINITY, -5.0f, 0.0f, 100.0f};
    const size_t count = sizeof(bad) / sizeof(bad[0]);
    for (size_t i = 0; i < count; i++) {
        for (size_t j = 0; j < count; j++) {
            AvatarCrop crop = {.zoom = bad[i], .pan_x = bad[j], .pan_y = bad[i]};
            CHECK(rect_is_inside(avatar_crop_rect(crop, 640, 480), 640, 480));
            crop = avatar_crop_pan_by(crop, 640, 480, bad[i], bad[j]);
            crop = avatar_crop_zoom_to(crop, 640, 480, bad[j]);
            CHECK(rect_is_inside(avatar_crop_rect(crop, 640, 480), 640, 480));
        }
    }
    CHECK(rect_is_inside(avatar_crop_rect((AvatarCrop){.zoom = 4.0f, .pan_x = 1.0f}, 2048, 1), 2048, 1));
}

static void test_zoom_slider(void) {
    CHECK(is_near(avatar_crop_zoom_at_fraction(0.0f), AVATAR_CROP_MIN_ZOOM));
    CHECK(is_near(avatar_crop_zoom_at_fraction(2.0f), AVATAR_CROP_MAX_ZOOM));
    AvatarCrop crop = {.zoom = avatar_crop_zoom_at_fraction(0.3f)};
    CHECK(is_near(avatar_crop_zoom_fraction(crop), 0.3f));
}

int main(void) {
    RUN_TEST(test_centered_rect);
    RUN_TEST(test_pan_follows_the_pointer);
    RUN_TEST(test_zoom_keeps_the_center);
    RUN_TEST(test_bad_values_stay_inside);
    RUN_TEST(test_zoom_slider);
    return test_finish("test_avatar_crop");
}
