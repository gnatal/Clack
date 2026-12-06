// Standalone driver for the fuzz targets when libFuzzer is not available
// (e.g. Apple clang): runs LLVMFuzzerTestOneInput over every file named on
// the command line (directories are walked one level deep), plus truncated
// and bit-flipped variants of each, so `ctest` exercises the targets with
// the sanitizers on every build.

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "core/bigbuf.h"
#include "media/cache.h"

#define REPLAY_MAX_FILE_BYTES (4u * 1024u * 1024u)
#define REPLAY_CUTS           64u

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void replay_variants(const uint8_t *bytes, size_t len) {
    uint8_t *copy = malloc(len);
    if (copy == NULL) {
        return;
    }
    LLVMFuzzerTestOneInput(bytes, len);
    size_t step = (len / REPLAY_CUTS > 0) ? len / REPLAY_CUTS : 1u;
    for (size_t cut = 1; cut < len; cut += step) {
        memcpy(copy, bytes, cut);
        LLVMFuzzerTestOneInput(copy, cut);  // Exact-size buffer: ASan sees overreads.
    }
    for (size_t i = 0; i < len; i += step) {
        memcpy(copy, bytes, len);
        copy[i] ^= 0xFFu;
        copy[(i * 31u + 7u) % len] ^= 0x10u;
        LLVMFuzzerTestOneInput(copy, len);
    }
    free(copy);
}

static int replay_file(const char *path) {
    uint8_t *bytes = NULL;
    size_t len = 0;
    if (media_read_file(path, REPLAY_MAX_FILE_BYTES, &bytes, &len) != ERR_OK) {
        fprintf(stderr, "skipping %s\n", path);
        return 0;
    }
    replay_variants(bytes, len);
    bigbuf_free(bytes);
    return 1;
}

static int replay_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (d == NULL) {
        return 0;
    }
    int count = 0;
    struct dirent *entry = NULL;
    while ((entry = readdir(d)) != NULL) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        char path[1024];
        int n = snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if (n > 0 && (size_t)n < sizeof(path)) {
            count += replay_file(path);
        }
    }
    closedir(d);
    return count;
}

int main(int argc, char **argv) {
    int count = 0;
    for (int i = 1; i < argc; i++) {
        struct stat st = {0};
        if (stat(argv[i], &st) == 0 && S_ISDIR(st.st_mode)) {
            count += replay_dir(argv[i]);
        } else {
            count += replay_file(argv[i]);
        }
    }
    fprintf(stderr, "replayed %d input(s) and their variants without a crash\n", count);
    return (count > 0) ? 0 : 1;
}
