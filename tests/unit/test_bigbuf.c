#include <stdint.h>
#include <string.h>

#include "core/bigbuf.h"
#include "test_util.h"

static void test_rejects_zero_and_overflow(void) {
    CHECK(bigbuf_alloc(0) == NULL);
    CHECK(bigbuf_alloc(SIZE_MAX) == NULL);
    CHECK(bigbuf_alloc(SIZE_MAX - 8u) == NULL);
    bigbuf_free(NULL);  // NULL-safe.
}

// Both sides of the mapping threshold (256 KiB): zeroed, aligned, writable
// to the last byte (ASan flags a short buffer in debug builds).
static void test_sizes_are_zeroed_and_writable(void) {
    const size_t sizes[] = {1u, 100u, 4096u, 256u * 1024u - 1u, 256u * 1024u, 3u * 1024u * 1024u + 7u};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        uint8_t *buf = bigbuf_alloc(sizes[s]);
        CHECK(buf != NULL);
        if (buf == NULL) {
            continue;
        }
        CHECK(((uintptr_t)buf % 16u) == 0);
        CHECK(buf[0] == 0 && buf[sizes[s] / 2u] == 0 && buf[sizes[s] - 1u] == 0);
        memset(buf, 0xAB, sizes[s]);
        CHECK(buf[sizes[s] - 1u] == 0xAB);
        bigbuf_free(buf);
    }
}

int main(void) {
    RUN_TEST(test_rejects_zero_and_overflow);
    RUN_TEST(test_sizes_are_zeroed_and_writable);
    return test_finish("bigbuf");
}
