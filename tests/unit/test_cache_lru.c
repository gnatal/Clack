#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bigbuf.h"
#include "crypto/crypto.h"
#include "media/cache.h"
#include "platform/plat_fs.h"
#include "test_util.h"

static void make_temp_dir(char *out, size_t cap, const char *tag) {
    uint8_t rnd[8] = {0};
    crypto_random_bytes(rnd, sizeof(rnd));
    char hex[17] = {0};
    for (size_t i = 0; i < sizeof(rnd); i++) {
        snprintf(hex + i * 2u, 3u, "%02x", rnd[i]);
    }
    snprintf(out, cap, "/tmp/clack_%s_%s", tag, hex);
}

static void remove_dir_tree(const char *dir) {
    PlatDir *d = NULL;
    if (plat_dir_open(dir, &d) == ERR_OK) {
        const char *name = NULL;
        while ((name = plat_dir_next(d)) != NULL) {
            char p[1024];
            snprintf(p, sizeof(p), "%s/%s", dir, name);
            plat_unlink(p);
        }
        plat_dir_close(&d);
    }
    plat_rmdir(dir);
}

static void fill_blob(uint8_t *buf, size_t len, uint8_t tag, uint8_t out_sha[ATTACH_SHA256_BYTES]) {
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)((tag + i) & 0xFFu);
    }
    crypto_sha256(bytes_make(buf, len), out_sha);
}

static void test_lru_eviction_order(void) {
    char dir[256];
    make_temp_dir(dir, sizeof(dir), "cache_lru");
    MediaCache *cache = NULL;
    CHECK(media_cache_open(dir, &cache) == ERR_OK);
    CHECK(media_cache_max_bytes(cache) == (uint64_t)MEDIA_CACHE_DEFAULT_MAX_MB * 1024ull * 1024ull);

    // Cap cache at 3000 bytes; each blob is 1000 bytes.
    media_cache_set_max_bytes(cache, 3000u);

    uint8_t data[4][1000];
    uint8_t sha[4][ATTACH_SHA256_BYTES];
    for (int i = 0; i < 4; i++) {
        fill_blob(data[i], sizeof(data[i]), (uint8_t)(i + 1), sha[i]);
    }

    CHECK(media_cache_put(cache, sha[0], bytes_make(data[0], 1000u)) == ERR_OK);
    CHECK(media_cache_put(cache, sha[1], bytes_make(data[1], 1000u)) == ERR_OK);
    CHECK(media_cache_put(cache, sha[2], bytes_make(data[2], 1000u)) == ERR_OK);

    // Touch blob 0 by reading it, so blob 1 becomes the least-recently-used.
    uint8_t *read_buf = NULL;
    size_t read_len = 0;
    CHECK(media_cache_read(cache, sha[0], 2000u, &read_buf, &read_len) == ERR_OK);
    CHECK(read_len == 1000u);
    bigbuf_free(read_buf);

    // Insert blob 3 -> total would be 4000 > 3000 -> blob 1 must be evicted!
    CHECK(media_cache_put(cache, sha[3], bytes_make(data[3], 1000u)) == ERR_OK);

    uint64_t total = 0;
    CHECK(media_cache_total_bytes(cache, &total) == ERR_OK);
    CHECK(total == 3000u);
    CHECK(media_cache_has(cache, sha[0], 1000u));
    CHECK(!media_cache_has(cache, sha[1], 1000u));
    CHECK(media_cache_has(cache, sha[2], 1000u));
    CHECK(media_cache_has(cache, sha[3], 1000u));

    // Lower cap to 1500 bytes and explicitly evict -> only 1 most recent blob stays.
    media_cache_set_max_bytes(cache, 1500u);
    uint64_t after = 0;
    uint32_t evicted = 0;
    CHECK(media_cache_evict(cache, &after, &evicted) == ERR_OK);
    CHECK(after == 1000u);
    CHECK(evicted == 2u);
    CHECK(media_cache_has(cache, sha[3], 1000u));

    media_cache_close(&cache);
    remove_dir_tree(dir);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    test_lru_eviction_order();
    return test_finish("cache_lru");
}
