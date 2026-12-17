// Part 22: FFmpeg loaded on first use. This test links clack_ffmpeg_lazy
// (CMake property CLACK_FFMPEG_LAZY), exactly like the desktop client:
// nothing of FFmpeg is loaded at start, media_init does not load it, and
// the first decode does, after which decoding behaves as with direct links.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/attachment.h"
#include "media/decode.h"
#include "media/ff_lazy.h"
#include "platform/plat_dl.h"
#include "platform/plat_mem.h"
#include "test_util.h"

#ifndef CLACK_FIXTURE_DIR
#error "CLACK_FIXTURE_DIR must point at tests/fixtures"
#endif

#define FIXTURE_MAX_BYTES (1024u * 1024u)

static uint8_t *read_fixture(const char *name, size_t *out_len) {
    char path[512];
    snprintf(path, sizeof(path), "%s/media/%s", CLACK_FIXTURE_DIR, name);
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    uint8_t *bytes = malloc(FIXTURE_MAX_BYTES);
    size_t len = (bytes != NULL) ? fread(bytes, 1, FIXTURE_MAX_BYTES, file) : 0;
    fclose(file);
    *out_len = len;
    return bytes;
}

static void test_not_loaded_at_start(void) {
    CHECK(!ff_lazy_is_loaded());
    media_init();  // Only records the log level.
    CHECK(!ff_lazy_is_loaded());
}

static void test_first_decode_loads(void) {
    size_t len = 0;
    uint8_t *png = read_fixture("tiny.png", &len);
    CHECK(png != NULL && len > 0);
    if (png == NULL) {
        return;
    }
    MediaImage image = {0};
    ErrCode err = media_decode_thumbnail((ByteSlice){png, len}, 64, &image);
    CHECK(err == ERR_OK);
    CHECK(ff_lazy_is_loaded());
    CHECK(image.width > 0 && image.height > 0 && image.pixels != NULL);
    media_image_free(&image);

    MediaInfo info = {0};
    CHECK(media_classify((ByteSlice){png, len}, &info) == ATTACH_KIND_IMAGE);
    free(png);
}

static void test_load_is_idempotent(void) {
    CHECK(ff_lazy_load());
    CHECK(ff_lazy_load());
    CHECK(ff_lazy_is_loaded());
}

static void test_dl_errors(void) {
    PlatLib *lib = NULL;
    CHECK(plat_dl_open("clack-no-such-library-xyz", &lib) == ERR_NOT_FOUND);
    CHECK(lib == NULL);
    CHECK(plat_dl_open("", &lib) == ERR_INVALID_ARG);
    CHECK(plat_dl_sym(NULL, "x") == NULL);
    char dir[1024];
    CHECK(plat_dl_exe_dir(dir, sizeof(dir)) == ERR_OK);
    CHECK(strlen(dir) > 0);
    CHECK(plat_dl_exe_dir(dir, 1) == ERR_INVALID_ARG);
}

static void test_mem_stats(void) {
    PlatMemStats stats;
    plat_mem_query(&stats);
#if defined(__APPLE__) || defined(__linux__) || defined(_WIN32)
    CHECK(stats.has_rss && stats.rss_bytes > 0);
#endif
    uint64_t bytes = 0;
    CHECK(plat_mem_parse_smaps_rollup("Rss: 900 kB\nPrivate_Dirty:   1200 kB\nSwap: 24 kB\n", &bytes));
    CHECK(bytes == (1200u + 24u) * 1024u);
    CHECK(plat_mem_parse_smaps_rollup("Private_Dirty: 4 kB\n", &bytes) && bytes == 4096u);
    CHECK(!plat_mem_parse_smaps_rollup("Rss: 1 kB\n", &bytes));
    CHECK(!plat_mem_parse_smaps_rollup("Private_Dirty: lots\n", &bytes));
    CHECK(!plat_mem_parse_smaps_rollup("Private_Dirty: 99999999999999999999999 kB\n", &bytes));
    CHECK(!plat_mem_parse_smaps_rollup(NULL, &bytes));
}

int main(void) {
    RUN_TEST(test_not_loaded_at_start);
    RUN_TEST(test_dl_errors);
    RUN_TEST(test_mem_stats);
    RUN_TEST(test_first_decode_loads);
    RUN_TEST(test_load_is_idempotent);
    return test_finish("test_ff_lazy");
}
