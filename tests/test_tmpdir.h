#ifndef CLACK_TEST_TMPDIR_H
#define CLACK_TEST_TMPDIR_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "platform/plat_fs.h"

#define TEST_TMP_PATH_BYTES 512u
#define TEST_TMP_MAX_DEPTH  2u

static inline bool test_tmp_make_dir(const char *tag, char out[TEST_TMP_PATH_BYTES]) {
    const char *base = getenv("TMPDIR");
    if (base == NULL || base[0] == '\0') {
        base = getenv("TEMP");
    }
    if (base == NULL || base[0] == '\0') {
        base = "/tmp";
    }
    uint8_t rnd[8] = {0};
    crypto_random_bytes(rnd, sizeof(rnd));
    char hex[2u * sizeof(rnd) + 1u] = {0};
    for (size_t i = 0; i < sizeof(rnd); i++) {
        snprintf(&hex[2u * i], 3u, "%02x", rnd[i]);
    }
    int n = snprintf(out, TEST_TMP_PATH_BYTES, "%s/clack-test-tmp-%s-%s", base, tag, hex);
    return n > 0 && (size_t)n < TEST_TMP_PATH_BYTES && plat_mkdir_private(out) == 0;
}

static inline void test_tmp_clear_dir(const char *dir, uint32_t depth) {
    PlatDir *d = NULL;
    if (depth > TEST_TMP_MAX_DEPTH || plat_dir_open(dir, &d) != ERR_OK) {
        return;
    }
    const char *name = NULL;
    while ((name = plat_dir_next(d)) != NULL) {
        char path[TEST_TMP_PATH_BYTES];
        int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
        if (n <= 0 || (size_t)n >= sizeof(path) || plat_unlink(path) == 0) {
            continue;
        }
        test_tmp_clear_dir(path, depth + 1u);
        plat_rmdir(path);
    }
    plat_dir_close(&d);
}

static inline void test_tmp_remove_dir(const char *dir) {
    if (dir[0] == '\0' || strstr(dir, "clack-test-tmp-") == NULL) {
        return;
    }
    test_tmp_clear_dir(dir, 0);
    plat_rmdir(dir);
}

#endif
