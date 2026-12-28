#include <sodium.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/bigbuf.h"
#include "crypto/crypto.h"
#include "core/emoji_data.h"
#include "core/profile.h"
#include "media/avatar.h"
#include "media/cache.h"
#include "media/decode.h"
#include "media/sniff.h"
#include "test_tmpdir.h"
#include "test_util.h"

#ifndef CLACK_FIXTURE_DIR
#error "CLACK_FIXTURE_DIR must point at tests/fixtures"
#endif

#define FIXTURE_MAX_BYTES (1024u * 1024u)
#define FLIP_ROUNDS       48u
#define FLIPS_PER_ROUND   6u

typedef struct {
    const char *name;
    AttachKind kind;
    bool has_picture;
} Fixture;

static const Fixture FIXTURES[] = {
    {"tiny.png", ATTACH_KIND_IMAGE, true},  {"tiny.jpg", ATTACH_KIND_IMAGE, true},
    {"tiny.gif", ATTACH_KIND_IMAGE, true},  {"tone.mp3", ATTACH_KIND_AUDIO, false},
    {"tone.wav", ATTACH_KIND_AUDIO, false}, {"clip.mp4", ATTACH_KIND_VIDEO, true},
};
#define FIXTURE_COUNT (sizeof(FIXTURES) / sizeof(FIXTURES[0]))

#define RUN_TEST_ARG(fn, arg)                   \
    do {                                        \
        fprintf(stderr, "- %s\n", #fn);         \
        fn(arg);                                \
    } while (0)

static bool load_fixture(const char *name, uint8_t **out_bytes, size_t *out_len) {
    char path[512];
    int n = snprintf(path, sizeof(path), "%s/media/%s", CLACK_FIXTURE_DIR, name);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return false;
    }
    return media_read_file(path, FIXTURE_MAX_BYTES, out_bytes, out_len) == ERR_OK;
}

static void exercise_decoders(ByteSlice data) {
    MediaInfo info = {0};
    if (media_probe(data, &info) == ERR_OK && info.has_video) {
        CHECK(info.width > 0 && info.height > 0);
    }
    (void)media_classify(data, NULL);
    (void)media_sniff(data);
    MediaImage image = {0};
    if (media_decode_thumbnail(data, 256, &image) == ERR_OK) {
        CHECK(image.pixels != NULL);
        CHECK(image.width >= 1 && image.width <= 256);
        CHECK(image.height >= 1 && image.height <= 256);
    }
    media_image_free(&image);
}

static void test_fixtures_decode(void) {
    for (size_t i = 0; i < FIXTURE_COUNT; i++) {
        uint8_t *bytes = NULL;
        size_t len = 0;
        CHECK(load_fixture(FIXTURES[i].name, &bytes, &len));
        if (bytes == NULL) {
            continue;
        }
        ByteSlice data = {bytes, len};
        CHECK(media_sniff(data) == FIXTURES[i].kind);
        MediaInfo info = {0};
        CHECK(media_classify(data, &info) == FIXTURES[i].kind);
        if (FIXTURES[i].has_picture) {
            CHECK(info.has_video && info.width == 64 && info.height == 48);
            MediaImage image = {0};
            CHECK(media_decode_thumbnail(data, 32, &image) == ERR_OK);
            CHECK(image.width == 32 && image.height == 24);
            media_image_free(&image);
            CHECK(image.pixels == NULL);
        } else {
            CHECK(info.has_audio && !info.has_video);
            CHECK(info.duration_ms > 0);
            MediaImage image = {0};
            CHECK(media_decode_thumbnail(data, 32, &image) == ERR_UNSUPPORTED_FORMAT);
        }
        bigbuf_free(bytes);
    }
}

static void test_decompression_bomb_is_refused(void) {
    uint8_t *bytes = NULL;
    size_t len = 0;
    CHECK(load_fixture("bomb.png", &bytes, &len));
    if (bytes == NULL) {
        return;
    }
    ByteSlice data = {bytes, len};
    MediaImage image = {0};
    CHECK(media_decode_thumbnail(data, 256, &image) != ERR_OK);
    CHECK(image.pixels == NULL);
    MediaInfo info = {0};
    CHECK(media_classify(data, &info) == ATTACH_KIND_FILE || !info.has_video);
    bigbuf_free(bytes);
}

static void test_truncated_inputs_fail_gracefully(void) {
    for (size_t i = 0; i < FIXTURE_COUNT; i++) {
        uint8_t *bytes = NULL;
        size_t len = 0;
        if (!load_fixture(FIXTURES[i].name, &bytes, &len)) {
            CHECK(false);
            continue;
        }
        size_t step = (len / 40u > 0) ? len / 40u : 1u;
        for (size_t cut = 1; cut < len; cut = (cut < 64u) ? cut + 1u : cut + step) {
            uint8_t *prefix = malloc(cut);
            CHECK(prefix != NULL);
            if (prefix == NULL) {
                break;
            }
            memcpy(prefix, bytes, cut);
            exercise_decoders((ByteSlice){prefix, cut});
            free(prefix);
        }
        bigbuf_free(bytes);
    }
}

static void flip_bytes(uint8_t *data, size_t len, const uint8_t seed[randombytes_SEEDBYTES]) {
    uint8_t noise[FLIPS_PER_ROUND * 5u];
    randombytes_buf_deterministic(noise, sizeof(noise), seed);
    for (size_t f = 0; f < FLIPS_PER_ROUND; f++) {
        const uint8_t *r = &noise[f * 5u];
        uint32_t pos = ((uint32_t)r[0] << 24) | ((uint32_t)r[1] << 16) | ((uint32_t)r[2] << 8) | r[3];
        uint8_t mask = (r[4] == 0) ? 0x01u : r[4];
        data[pos % len] ^= mask;
    }
}

static void test_bit_flipped_inputs_fail_gracefully(void) {
    for (size_t i = 0; i < FIXTURE_COUNT; i++) {
        uint8_t *bytes = NULL;
        size_t len = 0;
        if (!load_fixture(FIXTURES[i].name, &bytes, &len)) {
            CHECK(false);
            continue;
        }
        uint8_t *copy = malloc(len);
        CHECK(copy != NULL);
        for (uint32_t round = 0; copy != NULL && round < FLIP_ROUNDS; round++) {
            uint8_t seed[randombytes_SEEDBYTES] = {0};
            seed[0] = (uint8_t)i;
            seed[1] = (uint8_t)round;
            memcpy(copy, bytes, len);
            flip_bytes(copy, len, seed);
            exercise_decoders((ByteSlice){copy, len});
        }
        free(copy);
        bigbuf_free(bytes);
    }
}

static ErrCode decode_emote_fixture(const char *name, MediaEmote *out) {
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (!load_fixture(name, &bytes, &len)) {
        return ERR_IO;
    }
    ErrCode err = media_decode_emote((ByteSlice){bytes, len}, EMOTE_DISPLAY_PX, out);
    bigbuf_free(bytes);
    return err;
}

static void test_emotes_decode_into_strips(void) {
    MediaEmote still = {0};
    CHECK(decode_emote_fixture("tiny.png", &still) == ERR_OK);
    CHECK(still.reject.kind == EMOTE_REJECT_NONE);
    CHECK(still.frame_count == 1 && still.frame_px == EMOTE_DISPLAY_PX && still.pixels != NULL);
    media_emote_free(&still);
    CHECK(still.pixels == NULL);

    const char *animated[] = {"emote_anim.gif", "emote_anim.apng"};
    const uint32_t frames[] = {5, 4};
    for (size_t i = 0; i < 2; i++) {
        MediaEmote anim = {0};
        CHECK(decode_emote_fixture(animated[i], &anim) == ERR_OK);
        CHECK(anim.frame_count == frames[i]);
        for (uint32_t f = 0; f < anim.frame_count; f++) {
            CHECK(anim.delays_ms[f] >= 20 && anim.delays_ms[f] <= 10000);
        }
        size_t last = (size_t)anim.frame_px * anim.frame_count * anim.frame_px * 4u - 1u;
        CHECK(anim.pixels != NULL && anim.pixels[last] <= 255);
        media_emote_free(&anim);
    }
}

static void test_emote_limits_are_enforced(void) {
    MediaEmote out = {0};
    CHECK(decode_emote_fixture("emote_big.png", &out) == ERR_TOO_LARGE && out.pixels == NULL);
    CHECK(out.reject.kind == EMOTE_REJECT_DIMENSIONS && out.reject.width == 200 && out.reject.height == 200);
    CHECK(decode_emote_fixture("emote_many.gif", &out) == ERR_TOO_LARGE && out.pixels == NULL);
    CHECK(out.reject.kind == EMOTE_REJECT_FRAMES);
    CHECK(decode_emote_fixture("bomb.png", &out) != ERR_OK && out.pixels == NULL);
    static uint8_t big[EMOTE_MAX_BYTES + 1u];
    CHECK(media_decode_emote((ByteSlice){big, sizeof(big)}, EMOTE_DISPLAY_PX, &out) == ERR_TOO_LARGE);
    CHECK(out.reject.kind == EMOTE_REJECT_FILE_SIZE);
    uint8_t junk[64] = {0};
    CHECK(media_decode_emote((ByteSlice){junk, sizeof(junk)}, EMOTE_DISPLAY_PX, &out) != ERR_OK);
    CHECK(out.reject.kind == EMOTE_REJECT_FORMAT);
    CHECK(media_decode_emote((ByteSlice){junk, sizeof(junk)}, 0, &out) == ERR_INVALID_ARG);
}

typedef struct {
    uint8_t *bytes;
    size_t len;
    MediaEmote decoded;
} PreparedEmote;

static ErrCode prepare_fixture(const char *name, PreparedEmote *out, EmoteReject *reject) {
    uint8_t *source = NULL;
    size_t len = 0;
    *out = (PreparedEmote){0};
    if (!load_fixture(name, &source, &len)) {
        return ERR_IO;
    }
    ErrCode err = media_prepare_emote((ByteSlice){source, len}, &out->bytes, &out->len, reject);
    bigbuf_free(source);
    if (err == ERR_OK) {
        CHECK(out->len > 0 && out->len <= EMOTE_MAX_BYTES);
        CHECK(media_decode_emote((ByteSlice){out->bytes, out->len}, EMOTE_DISPLAY_PX, &out->decoded) == ERR_OK);
    }
    return err;
}

static void prepared_free(PreparedEmote *p) {
    bigbuf_free(p->bytes);
    p->bytes = NULL;
    media_emote_free(&p->decoded);
}

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static bool png_size_is(const PreparedEmote *p, uint32_t w, uint32_t h) {
    return p->len > 24 && memcmp(p->bytes + 12, "IHDR", 4) == 0 && read_be32(p->bytes + 16) == w &&
           read_be32(p->bytes + 20) == h;
}

static bool apng_control(const PreparedEmote *p, uint32_t *out_frames, uint32_t *out_plays) {
    for (size_t i = 0; i + 12 <= p->len; i++) {
        if (memcmp(p->bytes + i, "acTL", 4) == 0) {
            *out_frames = read_be32(p->bytes + i + 4);
            *out_plays = read_be32(p->bytes + i + 8);
            return true;
        }
    }
    return false;
}

static uint32_t total_delay_ms(const MediaEmote *e) {
    uint32_t total = 0;
    for (uint32_t i = 0; i < e->frame_count; i++) {
        total += e->delays_ms[i];
    }
    return total;
}

static void test_prepare_shrinks_stills(void) {
    PreparedEmote p = {0};
    EmoteReject reject = {0};
    CHECK(prepare_fixture("emote_source_photo.jpg", &p, &reject) == ERR_OK);
    CHECK(png_size_is(&p, 128, 96) && p.decoded.frame_count == 1);
    prepared_free(&p);
    CHECK(prepare_fixture("emote_big.png", &p, &reject) == ERR_OK && png_size_is(&p, 128, 128));
    prepared_free(&p);
    CHECK(prepare_fixture("tiny.jpg", &p, &reject) == ERR_OK && png_size_is(&p, 64, 48));
    prepared_free(&p);
}

static void test_prepare_thins_long_animations(void) {
    PreparedEmote p = {0};
    EmoteReject reject = {0};
    uint32_t frames = 0;
    uint32_t plays = 1;
    CHECK(prepare_fixture("emote_many.gif", &p, &reject) == ERR_OK);
    CHECK(apng_control(&p, &frames, &plays) && frames == 40 && plays == 0);
    CHECK(p.decoded.frame_count == 40 && total_delay_ms(&p.decoded) == 3200);
    prepared_free(&p);
    CHECK(prepare_fixture("emote_source_long.gif", &p, &reject) == ERR_OK);
    CHECK(png_size_is(&p, 128, 96) || png_size_is(&p, 96, 72) || png_size_is(&p, 64, 48));
    CHECK(p.decoded.frame_count > 1 && p.decoded.frame_count <= EMOTE_MAX_FRAMES);
    CHECK(total_delay_ms(&p.decoded) == 6000);
    prepared_free(&p);
    CHECK(prepare_fixture("emote_anim.gif", &p, &reject) == ERR_OK);
    CHECK(apng_control(&p, &frames, &plays) && frames == 5 && plays == 0);
    CHECK(p.decoded.frame_count == 5 && total_delay_ms(&p.decoded) == 500);
    prepared_free(&p);
}

static void test_prepare_refusals(void) {
    PreparedEmote p = {0};
    EmoteReject reject = {0};
    uint8_t *bytes = NULL;
    size_t len = 0;
    uint8_t junk[256] = {0};
    CHECK(media_prepare_emote((ByteSlice){junk, sizeof(junk)}, &bytes, &len, &reject) != ERR_OK);
    CHECK(reject.kind == EMOTE_REJECT_FORMAT && bytes == NULL);
    static uint8_t huge[EMOTE_MAX_SOURCE_BYTES + 1u];
    CHECK(media_prepare_emote((ByteSlice){huge, sizeof(huge)}, &bytes, &len, &reject) == ERR_TOO_LARGE);
    CHECK(reject.kind == EMOTE_REJECT_FILE_SIZE && bytes == NULL);
    CHECK(prepare_fixture("bomb.png", &p, &reject) != ERR_OK && p.bytes == NULL);
    CHECK(reject.kind == EMOTE_REJECT_DIMENSIONS);
    CHECK(media_prepare_emote((ByteSlice){junk, sizeof(junk)}, NULL, &len, &reject) == ERR_INVALID_ARG);
}

#define EXIF_SECRET "GPS 37.7749N 122.4194W serial CAM-31337"

static bool bytes_contain(const uint8_t *hay, size_t len, const char *needle) {
    size_t n = strlen(needle);
    for (size_t i = 0; i + n <= len; i++) {
        if (memcmp(&hay[i], needle, n) == 0) {
            return true;
        }
    }
    return false;
}

static uint8_t *jpeg_with_exif(const uint8_t *jpeg, size_t len, size_t *out_len) {
    static const char payload[] = "Exif\0\0" EXIF_SECRET;
    size_t payload_len = sizeof(payload) - 1u;
    size_t segment_len = 2u + 2u + payload_len;
    uint8_t *out = malloc(len + segment_len);
    if (out == NULL || len < 2 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) {
        free(out);
        return NULL;
    }
    out[0] = 0xFF;
    out[1] = 0xD8;
    out[2] = 0xFF;
    out[3] = 0xE1;
    out[4] = (uint8_t)((payload_len + 2u) >> 8);
    out[5] = (uint8_t)(payload_len + 2u);
    memcpy(&out[6], payload, payload_len);
    memcpy(&out[2 + segment_len], &jpeg[2], len - 2);
    *out_len = len + segment_len;
    return out;
}

static void check_rendition(const uint8_t *png, size_t len, uint32_t px) {
    CHECK(png != NULL && len > 0 && len <= AVATAR_MAX_SOURCE_BYTES);
    CHECK(!bytes_contain(png, len, EXIF_SECRET));
    MediaImage image = {0};
    CHECK(media_decode_thumbnail((ByteSlice){png, len}, 4096, &image) == ERR_OK);
    CHECK(image.width == px && image.height == px);
    media_image_free(&image);
}

static void test_avatar_upload_strips_metadata(void) {
    uint8_t *photo = NULL;
    size_t photo_len = 0;
    CHECK(load_fixture("emote_source_photo.jpg", &photo, &photo_len));
    size_t tagged_len = 0;
    uint8_t *tagged = (photo != NULL) ? jpeg_with_exif(photo, photo_len, &tagged_len) : NULL;
    CHECK(tagged != NULL && bytes_contain(tagged, tagged_len, EXIF_SECRET));
    if (tagged == NULL) {
        bigbuf_free(photo);
        return;
    }
    MediaImage square = {0};
    CHECK(media_avatar_crop((ByteSlice){tagged, tagged_len}, AVATAR_MAX_PICK_BYTES, AVATAR_MAX_PICK_SIDE,
                            AVATAR_UPLOAD_PX, &square) == ERR_OK);
    CHECK(square.width == AVATAR_UPLOAD_PX && square.height == AVATAR_UPLOAD_PX);
    uint8_t *png = NULL;
    size_t png_len = 0;
    CHECK(media_encode_png(&square, &png, &png_len) == ERR_OK);
    check_rendition(png, png_len, AVATAR_UPLOAD_PX);
    bigbuf_free(png);
    media_image_free(&square);
    free(tagged);
    bigbuf_free(photo);
}

static bool make_quadrant_png(uint8_t **out_png, size_t *out_len) {
    const uint32_t w = 400u;
    const uint32_t h = 200u;
    uint8_t *pixels = malloc((size_t)w * h * 4u);
    if (pixels == NULL) {
        return false;
    }
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint8_t *p = &pixels[((size_t)y * w + x) * 4u];
            p[0] = (x < w / 2u) ? 255u : 0u;
            p[1] = (y < h / 2u) ? 255u : 0u;
            p[2] = 0u;
            p[3] = 255u;
        }
    }
    MediaImage image = {.pixels = pixels, .width = w, .height = h};
    ErrCode err = media_encode_png(&image, out_png, out_len);
    free(pixels);
    return err == ERR_OK;
}

static bool square_is_color(const MediaImage *image, bool is_red, bool is_green) {
    for (size_t i = 0; i < (size_t)image->width * image->height; i++) {
        const uint8_t *p = &image->pixels[i * 4u];
        if ((p[0] > 127u) != is_red || (p[1] > 127u) != is_green) {
            return false;
        }
    }
    return image->width > 0u;
}

static void test_avatar_crop_region(void) {
    uint8_t *png = NULL;
    size_t png_len = 0;
    CHECK(make_quadrant_png(&png, &png_len));
    for (int corner = 0; corner < 4; corner++) {
        bool is_left = (corner & 1) == 0;
        bool is_top = (corner & 2) == 0;
        AvatarCrop crop = {.zoom = 2.5f, .pan_x = is_left ? -1.0f : 1.0f, .pan_y = is_top ? -1.0f : 1.0f};
        MediaImage square = {0};
        CHECK(media_avatar_crop_region((ByteSlice){png, png_len}, AVATAR_MAX_PICK_BYTES, AVATAR_MAX_PICK_SIDE,
                                       crop, 64u, &square) == ERR_OK);
        CHECK(square_is_color(&square, is_left, is_top));
        media_image_free(&square);
    }
    MediaImage preview = {0};
    CHECK(media_avatar_decode((ByteSlice){png, png_len}, AVATAR_MAX_PICK_BYTES, AVATAR_MAX_PICK_SIDE, 100u,
                              &preview) == ERR_OK);
    CHECK(preview.width == 100u && preview.height == 50u);
    media_image_free(&preview);
    CHECK(media_avatar_decode((ByteSlice){png, png_len}, 10u, AVATAR_MAX_PICK_SIDE, 100u, &preview) ==
          ERR_TOO_LARGE);
    CHECK(media_avatar_decode((ByteSlice){png, png_len}, AVATAR_MAX_PICK_BYTES, 399u, 100u, &preview) ==
          ERR_TOO_LARGE);
    CHECK(preview.pixels == NULL);
    bigbuf_free(png);
}

static ErrCode try_crop(const uint8_t *bytes, size_t len) {
    MediaImage square = {0};
    ErrCode err = media_avatar_crop((ByteSlice){bytes, len}, AVATAR_MAX_PICK_BYTES, AVATAR_MAX_PICK_SIDE,
                                    AVATAR_UPLOAD_PX, &square);
    CHECK((err == ERR_OK) == (square.pixels != NULL));
    media_image_free(&square);
    return err;
}

static void test_avatar_refusals(void) {
    uint8_t junk[4096];
    randombytes_buf(junk, sizeof(junk));
    CHECK(try_crop(junk, sizeof(junk)) == ERR_UNSUPPORTED_FORMAT);

    uint8_t *tone = NULL;
    size_t tone_len = 0;
    CHECK(load_fixture("tone.mp3", &tone, &tone_len));
    CHECK(try_crop(tone, tone_len) != ERR_OK);
    bigbuf_free(tone);

    uint8_t *bomb = NULL;
    size_t bomb_len = 0;
    CHECK(load_fixture("bomb.png", &bomb, &bomb_len));
    CHECK(try_crop(bomb, bomb_len) != ERR_OK);
    bigbuf_free(bomb);

    uint8_t pixels[16 * 16 * 4];
    memset(pixels, 0xFF, sizeof(pixels));
    MediaImage img = {.pixels = pixels, .width = 16, .height = 16};
    media_image_mask_circle(&img);
    CHECK(pixels[3] == 0 && pixels[(8 * 16 + 8) * 4 + 3] == 0xFF);
}

static void test_garbage_and_bad_args(void) {
    uint8_t zeros[4096] = {0};
    MediaImage image = {0};
    MediaInfo info = {0};
    CHECK(media_decode_thumbnail((ByteSlice){zeros, sizeof(zeros)}, 64, &image) != ERR_OK);
    CHECK(media_probe((ByteSlice){zeros, sizeof(zeros)}, &info) != ERR_OK);
    CHECK(media_classify((ByteSlice){zeros, sizeof(zeros)}, NULL) == ATTACH_KIND_FILE);
    CHECK(media_probe((ByteSlice){NULL, 0}, &info) == ERR_INVALID_ARG);
    CHECK(media_decode_thumbnail((ByteSlice){zeros, 1}, 0, &image) == ERR_INVALID_ARG);
    CHECK(media_decode_thumbnail((ByteSlice){zeros, 1}, 64, NULL) == ERR_INVALID_ARG);
}

static void test_sniff_magic_numbers(void) {
    static const uint8_t png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    static const uint8_t jpg[] = {0xFF, 0xD8, 0xFF, 0xE0};
    static const uint8_t webp[] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P'};
    static const uint8_t wav[] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
    static const uint8_t m4a[] = {0, 0, 0, 0x20, 'f', 't', 'y', 'p', 'M', '4', 'A', ' '};
    static const uint8_t mp4[] = {0, 0, 0, 0x20, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm'};
    static const uint8_t mkv[] = {0x1A, 0x45, 0xDF, 0xA3};
    static const uint8_t elf[] = {0x7F, 'E', 'L', 'F', 2, 1, 1, 0};
    static const uint8_t pdf[] = {'%', 'P', 'D', 'F', '-', '1', '.', '7'};
    CHECK(media_sniff((ByteSlice){png, sizeof(png)}) == ATTACH_KIND_IMAGE);
    CHECK(media_sniff((ByteSlice){jpg, sizeof(jpg)}) == ATTACH_KIND_IMAGE);
    CHECK(media_sniff((ByteSlice){webp, sizeof(webp)}) == ATTACH_KIND_IMAGE);
    CHECK(media_sniff((ByteSlice){wav, sizeof(wav)}) == ATTACH_KIND_AUDIO);
    CHECK(media_sniff((ByteSlice){m4a, sizeof(m4a)}) == ATTACH_KIND_AUDIO);
    CHECK(media_sniff((ByteSlice){mp4, sizeof(mp4)}) == ATTACH_KIND_VIDEO);
    CHECK(media_sniff((ByteSlice){mkv, sizeof(mkv)}) == ATTACH_KIND_VIDEO);
    CHECK(media_sniff((ByteSlice){elf, sizeof(elf)}) == ATTACH_KIND_FILE);
    CHECK(media_sniff((ByteSlice){pdf, sizeof(pdf)}) == ATTACH_KIND_FILE);
    CHECK(media_sniff((ByteSlice){png, 3}) == ATTACH_KIND_FILE);
    CHECK(media_sniff((ByteSlice){NULL, 0}) == ATTACH_KIND_FILE);
}

static void test_fit_size(void) {
    uint32_t w = 0;
    uint32_t h = 0;
    media_fit_size(4000, 3000, 400, &w, &h);
    CHECK(w == 400 && h == 300);
    media_fit_size(100, 5000, 400, &w, &h);
    CHECK(w == 8 && h == 400);
    media_fit_size(64, 48, 400, &w, &h);
    CHECK(w == 64 && h == 48);
    media_fit_size(16384, 1, 64, &w, &h);
    CHECK(w == 64 && h == 1);
    media_fit_size(0, 10, 64, &w, &h);
    CHECK(w == 1 && h == 1);
}

static void test_cache_round_trip_and_integrity(char *dir) {
    MediaCache *cache = NULL;
    CHECK(media_cache_open(dir, &cache) == ERR_OK);
    if (cache == NULL) {
        return;
    }
    static const uint8_t body[] = "hello, cache";
    ByteSlice data = {body, sizeof(body) - 1u};
    uint8_t sha[ATTACH_SHA256_BYTES];
    crypto_sha256(data, sha);
    CHECK(!media_cache_has(cache, sha, data.len));

    uint8_t wrong[ATTACH_SHA256_BYTES];
    memcpy(wrong, sha, sizeof(wrong));
    wrong[0] ^= 1u;
    CHECK(media_cache_put(cache, wrong, data) == ERR_INTEGRITY);
    CHECK(!media_cache_has(cache, wrong, data.len));

    CHECK(media_cache_put(cache, sha, data) == ERR_OK);
    CHECK(media_cache_has(cache, sha, data.len));
    CHECK(!media_cache_has(cache, sha, data.len + 1u));

    char path[MEDIA_CACHE_PATH_BYTES];
    char hex[ATTACH_HEX_CHARS + 1];
    attachment_hex(sha, hex);
    CHECK(media_cache_path(cache, sha, path) == ERR_OK);
    CHECK(strstr(path, hex) != NULL);

    uint8_t *read_back = NULL;
    size_t len = 0;
    CHECK(media_cache_read(cache, sha, 4, &read_back, &len) == ERR_TOO_LARGE);
    CHECK(read_back == NULL);
    CHECK(media_cache_read(cache, sha, ATTACH_MAX_BYTES, &read_back, &len) == ERR_OK);
    CHECK(len == data.len && read_back != NULL && memcmp(read_back, body, len) == 0);
    bigbuf_free(read_back);
    CHECK(media_cache_read(cache, wrong, ATTACH_MAX_BYTES, &read_back, &len) == ERR_NOT_FOUND);
    unlink(path);
    media_cache_close(&cache);
    CHECK(cache == NULL);
}

static void test_read_file_refuses_directories(char *dir) {
    uint8_t *bytes = NULL;
    size_t len = 0;
    CHECK(media_read_file(dir, ATTACH_MAX_BYTES, &bytes, &len) == ERR_IO);
    CHECK(bytes == NULL);
    CHECK(media_read_file("/nonexistent/clack/file", ATTACH_MAX_BYTES, &bytes, &len) == ERR_NOT_FOUND);

    char empty_path[TEST_TMP_PATH_BYTES + 32];
    snprintf(empty_path, sizeof(empty_path), "%s/empty.txt", dir);
    FILE *f = fopen(empty_path, "wb");
    CHECK(f != NULL);
    if (f != NULL) {
        fclose(f);
        CHECK(media_read_file(empty_path, ATTACH_MAX_BYTES, &bytes, &len) == ERR_FRAME_EMPTY);
        CHECK(bytes == NULL);
        unlink(empty_path);
    }

    char big_path[TEST_TMP_PATH_BYTES + 32];
    snprintf(big_path, sizeof(big_path), "%s/big.bin", dir);
    f = fopen(big_path, "wb");
    CHECK(f != NULL);
    if (f != NULL) {
        CHECK(fwrite("0123456789abcdef", 1, 16, f) == 16);
        fclose(f);
        CHECK(media_read_file(big_path, 8u, &bytes, &len) == ERR_TOO_LARGE);
        CHECK(bytes == NULL);
#ifndef _WIN32
        if (geteuid() != 0 && chmod(big_path, 0) == 0) {
            CHECK(media_read_file(big_path, ATTACH_MAX_BYTES, &bytes, &len) == ERR_FORBIDDEN);
            CHECK(bytes == NULL);
            chmod(big_path, 0600);
        }
#endif
        unlink(big_path);
    }
}

static void run_cache_tests(void) {
    char dir[TEST_TMP_PATH_BYTES];
    if (!test_tmp_make_dir("media", dir)) {
        CHECK(false);
        return;
    }
    RUN_TEST_ARG(test_cache_round_trip_and_integrity, dir);
    RUN_TEST_ARG(test_read_file_refuses_directories, dir);
    test_tmp_remove_dir(dir);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    media_init();
    RUN_TEST(test_sniff_magic_numbers);
    RUN_TEST(test_fit_size);
    RUN_TEST(test_fixtures_decode);
    RUN_TEST(test_decompression_bomb_is_refused);
    RUN_TEST(test_garbage_and_bad_args);
    RUN_TEST(test_avatar_upload_strips_metadata);
    RUN_TEST(test_avatar_crop_region);
    RUN_TEST(test_avatar_refusals);
    RUN_TEST(test_emotes_decode_into_strips);
    RUN_TEST(test_emote_limits_are_enforced);
    RUN_TEST(test_prepare_shrinks_stills);
    RUN_TEST(test_prepare_thins_long_animations);
    RUN_TEST(test_prepare_refusals);
    RUN_TEST(test_truncated_inputs_fail_gracefully);
    RUN_TEST(test_bit_flipped_inputs_fail_gracefully);
    run_cache_tests();
    return test_finish("test_media_decode");
}
