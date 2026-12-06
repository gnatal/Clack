#include "core/bigbuf.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define BIGBUF_IS_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define BIGBUF_IS_ASAN 1
#endif

// Under ASan, plain calloc keeps bounds checking on these buffers; mapped
// pages are invisible to it. Windows has no mmap; it gets calloc too.
#if !defined(BIGBUF_IS_ASAN) && !defined(_WIN32)
#define BIGBUF_USE_MMAP 1
#include <sys/mman.h>
#endif

// Smaller buffers are cheap for malloc to recycle; mapping each one would
// round it up to whole pages and cost a system call.
#define BIGBUF_MAP_MIN_BYTES ((size_t)256u * 1024u)
#define BIGBUF_MAGIC         0xB16B0F5Eu
// A multiple of 16, so the payload keeps malloc's 16-byte alignment (mmap
// returns page-aligned memory, calloc 16-byte aligned).
#define BIGBUF_HEADER_BYTES  64u

typedef struct {
    size_t total;  // Header + payload, as passed to mmap/calloc.
    uint32_t magic;
    uint32_t is_mapped;
} BigBufHeader;

_Static_assert(sizeof(BigBufHeader) <= BIGBUF_HEADER_BYTES, "header must fit its slot");

static void *bigbuf_map(size_t total, uint32_t *out_is_mapped) {
    *out_is_mapped = 0;
#ifdef BIGBUF_USE_MMAP
    if (total >= BIGBUF_MAP_MIN_BYTES) {
        void *base = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (base == MAP_FAILED) {
            return NULL;
        }
        *out_is_mapped = 1;
        return base;  // Fresh anonymous pages are already zero.
    }
#endif
    return calloc(1, total);
}

void *bigbuf_alloc(size_t size) {
    if (size == 0 || size > SIZE_MAX - BIGBUF_HEADER_BYTES) {
        return NULL;
    }
    size_t total = size + BIGBUF_HEADER_BYTES;
    uint32_t is_mapped = 0;
    uint8_t *base = bigbuf_map(total, &is_mapped);
    if (base == NULL) {
        return NULL;
    }
    BigBufHeader header = {.total = total, .magic = BIGBUF_MAGIC, .is_mapped = is_mapped};
    memcpy(base, &header, sizeof(header));
    return &base[BIGBUF_HEADER_BYTES];
}

void bigbuf_free(void *ptr) {
    if (ptr == NULL) {
        return;
    }
    uint8_t *base = (uint8_t *)ptr - BIGBUF_HEADER_BYTES;
    BigBufHeader header = {0};
    memcpy(&header, base, sizeof(header));
    if (header.magic != BIGBUF_MAGIC) {
        abort();  // Not from bigbuf_alloc (or already freed): stop before corrupting the heap.
    }
    BigBufHeader dead = header;
    dead.magic = 0;  // Catches a double free on the calloc path.
    memcpy(base, &dead, sizeof(dead));
#ifdef BIGBUF_USE_MMAP
    if (header.is_mapped != 0) {
        munmap(base, header.total);
        return;
    }
#endif
    free(base);
}
