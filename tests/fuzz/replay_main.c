#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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
        LLVMFuzzerTestOneInput(copy, cut);
    }
    for (size_t i = 0; i < len; i += step) {
        memcpy(copy, bytes, len);
        copy[i] ^= 0xFFu;
        copy[(i * 31u + 7u) % len] ^= 0x10u;
        LLVMFuzzerTestOneInput(copy, len);
    }
    free(copy);
}

static uint8_t *replay_read_file(const char *path, size_t *out_len) {
    struct stat st = {0};
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (uint64_t)st.st_size > REPLAY_MAX_FILE_BYTES) {
        return NULL;
    }
    size_t len = (size_t)st.st_size;
    uint8_t *bytes = malloc(len);
    FILE *f = fopen(path, "rb");
    bool is_read = bytes != NULL && f != NULL && fread(bytes, 1, len, f) == len;
    if (f != NULL) {
        fclose(f);
    }
    if (!is_read) {
        free(bytes);
        return NULL;
    }
    *out_len = len;
    return bytes;
}

static int replay_file(const char *path) {
    size_t len = 0;
    uint8_t *bytes = replay_read_file(path, &len);
    if (bytes == NULL) {
        fprintf(stderr, "skipping %s\n", path);
        return 0;
    }
    replay_variants(bytes, len);
    free(bytes);
    bytes = NULL;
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
