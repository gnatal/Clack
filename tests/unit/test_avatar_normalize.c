#include <png.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "core/profile.h"
#include "media/avatar_normalize.h"
#include "test_util.h"

#define TEST_MAX_PNG (1024u * 1024u)
#define TEXT_SECRET  "GPS 48.8584N 2.2945E"

static const uint8_t RED[4] = {200, 10, 20, 255};
static const uint8_t BLUE[4] = {10, 20, 200, 255};

static uint8_t *make_png(uint32_t w, uint32_t h, uint32_t band, size_t *out_len) {
    uint8_t *pixels = calloc((size_t)w * h, 4u);
    uint8_t *png = malloc(TEST_MAX_PNG);
    if (pixels == NULL || png == NULL) {
        abort();
    }
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            bool is_edge = x < band || x >= w - band;
            memcpy(&pixels[((size_t)y * w + x) * 4u], is_edge ? BLUE : RED, 4u);
        }
    }
    png_image image = {0};
    image.version = PNG_IMAGE_VERSION;
    image.width = w;
    image.height = h;
    image.format = PNG_FORMAT_RGBA;
    png_alloc_size_t len = TEST_MAX_PNG;
    CHECK(png_image_write_to_memory(&image, png, &len, 0, pixels, 0, NULL) != 0);
    free(pixels);
    *out_len = len;
    return png;
}

static bool is_solid(const uint8_t *bytes, size_t len, uint32_t px, const uint8_t color[4]) {
    png_image image = {0};
    image.version = PNG_IMAGE_VERSION;
    if (png_image_begin_read_from_memory(&image, bytes, len) == 0 || image.width != px || image.height != px) {
        png_image_free(&image);
        return false;
    }
    image.format = PNG_FORMAT_RGBA;
    uint8_t *pixels = malloc((size_t)px * px * 4u);
    bool is_ok = pixels != NULL && png_image_finish_read(&image, NULL, pixels, 0, NULL) != 0;
    for (size_t i = 0; is_ok && i < (size_t)px * px; i++) {
        is_ok = memcmp(&pixels[i * 4u], color, 4u) == 0;
    }
    free(pixels);
    return is_ok;
}

static bool contains(const uint8_t *hay, size_t len, const char *needle) {
    size_t n = strlen(needle);
    for (size_t i = 0; i + n <= len; i++) {
        if (memcmp(&hay[i], needle, n) == 0) {
            return true;
        }
    }
    return false;
}

static void test_center_crop_at_every_scale(void) {
    static const uint32_t sizes[][3] = {{512, 512, 0}, {900, 300, 300}, {300, 64, 118}, {1, 1, 0}, {2048, 100, 974}};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        size_t len = 0;
        uint8_t *png = make_png(sizes[i][0], sizes[i][1], sizes[i][2], &len);
        AvatarRenditions out = {0};
        CHECK(media_avatar_normalize(bytes_make(png, len), &out) == ERR_OK);
        CHECK(out.large_len <= AVATAR_MAX_BYTES && is_solid(out.large, out.large_len, AVATAR_LARGE_PX, RED));
        CHECK(out.small_len <= AVATAR_MAX_BYTES && is_solid(out.small, out.small_len, AVATAR_SMALL_PX, RED));
        media_avatar_renditions_free(&out);
        CHECK(out.large == NULL && out.small == NULL);
        free(png);
    }
}

static void test_metadata_is_dropped(void) {
    size_t len = 0;
    uint8_t *png = make_png(64, 64, 0, &len);
    static const char text[] = "Comment\0" TEXT_SECRET;
    uint8_t chunk[12 + sizeof(text) - 1u];
    uint32_t text_len = (uint32_t)(sizeof(text) - 1u);
    png_save_uint_32(chunk, text_len);
    memcpy(&chunk[4], "tEXt", 4);
    memcpy(&chunk[8], text, text_len);
    png_save_uint_32(&chunk[8 + text_len], 0);
    size_t header = 8u + 25u;
    uint8_t *tagged = malloc(len + sizeof(chunk));
    CHECK(tagged != NULL);
    memcpy(tagged, png, header);
    memcpy(&tagged[header], chunk, sizeof(chunk));
    memcpy(&tagged[header + sizeof(chunk)], &png[header], len - header);
    CHECK(contains(tagged, len + sizeof(chunk), TEXT_SECRET));

    AvatarRenditions out = {0};
    CHECK(media_avatar_normalize(bytes_make(tagged, len + sizeof(chunk)), &out) == ERR_OK);
    CHECK(!contains(out.large, out.large_len, TEXT_SECRET) && !contains(out.small, out.small_len, TEXT_SECRET));
    media_avatar_renditions_free(&out);
    free(tagged);
    free(png);
}

static void test_worst_case_fits_the_cap(void) {
    static uint8_t noise[AVATAR_LARGE_PX * AVATAR_LARGE_PX * 4u];
    uint32_t state = 12345u;
    for (size_t i = 0; i < sizeof(noise); i++) {
        state = state * 1664525u + 1013904223u;
        noise[i] = (uint8_t)(state >> 24);
    }
    png_image image = {0};
    image.version = PNG_IMAGE_VERSION;
    image.width = AVATAR_LARGE_PX;
    image.height = AVATAR_LARGE_PX;
    image.format = PNG_FORMAT_RGBA;
    static uint8_t png[TEST_MAX_PNG];
    png_alloc_size_t len = sizeof(png);
    CHECK(png_image_write_to_memory(&image, png, &len, 0, noise, 0, NULL) != 0);
    AvatarRenditions out = {0};
    CHECK(media_avatar_normalize(bytes_make(png, len), &out) == ERR_OK);
    CHECK(out.large_len > sizeof(noise) / 2u && out.large_len <= AVATAR_MAX_BYTES);
    media_avatar_renditions_free(&out);
}

static void test_refusals(void) {
    AvatarRenditions out = {0};
    size_t len = 0;
    CHECK(media_avatar_normalize(bytes_make(NULL, 0), &out) == ERR_INVALID_ARG);
    static const uint8_t jpeg[16] = {0xFF, 0xD8, 0xFF, 0xE0};
    CHECK(media_avatar_normalize(bytes_make(jpeg, sizeof(jpeg)), &out) == ERR_UNSUPPORTED_FORMAT);

    uint8_t *wide = make_png(AVATAR_MAX_SOURCE_SIDE + 1u, 4, 0, &len);
    CHECK(media_avatar_normalize(bytes_make(wide, len), &out) == ERR_TOO_LARGE);
    CHECK(media_avatar_normalize(bytes_make(wide, AVATAR_MAX_SOURCE_BYTES + 1u), &out) == ERR_TOO_LARGE);
    free(wide);

    uint8_t *png = make_png(200, 200, 20, &len);
    for (size_t cut = 0; cut < len; cut++) {
        (void)media_avatar_normalize(bytes_make(png, cut), &out);
        media_avatar_renditions_free(&out);
    }
    for (size_t at = 8; at < len; at++) {
        png[at] ^= 0x5Au;
        (void)media_avatar_normalize(bytes_make(png, len), &out);
        media_avatar_renditions_free(&out);
        png[at] ^= 0x5Au;
    }
    free(png);
}

int main(void) {
    RUN_TEST(test_center_crop_at_every_scale);
    RUN_TEST(test_metadata_is_dropped);
    RUN_TEST(test_worst_case_fits_the_cap);
    RUN_TEST(test_refusals);
    return test_finish("avatar_normalize");
}
