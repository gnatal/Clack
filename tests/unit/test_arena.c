#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "core/arena.h"
#include "test_util.h"

static void test_init_rejects_bad_args(void) {
    Arena arena = {0};
    CHECK(arena_init(NULL, 64) == ERR_INVALID_ARG);
    CHECK(arena_init(&arena, 0) == ERR_INVALID_ARG);
}

static void test_alloc_is_aligned_and_zeroed(void) {
    Arena arena = {0};
    CHECK(arena_init(&arena, 1024) == ERR_OK);
    uint8_t *one = arena_alloc(&arena, 1, 1);
    uint64_t *eight = arena_alloc(&arena, sizeof(uint64_t), 8);
    CHECK(one != NULL && eight != NULL);
    CHECK(((uintptr_t)eight % 8) == 0);
    CHECK(*eight == 0);
    uint8_t *block = arena_alloc(&arena, 100, 16);
    CHECK(block != NULL && ((uintptr_t)block % 16) == 0);
    for (size_t i = 0; i < 100; i++) {
        CHECK(block[i] == 0);
    }
    arena_destroy(&arena);
}

static void test_exhaustion_returns_null(void) {
    Arena arena = {0};
    CHECK(arena_init(&arena, 64) == ERR_OK);
    CHECK(arena_alloc(&arena, 64, 1) != NULL);
    CHECK(arena_alloc(&arena, 1, 1) == NULL);
    CHECK(arena.used == 64);
    arena_destroy(&arena);
}

static void test_exact_bounds(void) {
    Arena arena = {0};
    CHECK(arena_init(&arena, 32) == ERR_OK);
    CHECK(arena_alloc(&arena, 33, 1) == NULL);
    CHECK(arena.used == 0);  // A failed allocation must not consume space.
    CHECK(arena_alloc(&arena, 32, 1) != NULL);
    arena_destroy(&arena);
}

static void test_reset_reuses_memory(void) {
    Arena arena = {0};
    CHECK(arena_init(&arena, 128) == ERR_OK);
    uint8_t *first = arena_alloc(&arena, 100, 1);
    CHECK(first != NULL);
    memset(first, 0xAB, 100);
    arena_reset(&arena);
    CHECK(arena.used == 0);
    CHECK(arena.peak == 100);
    uint8_t *second = arena_alloc(&arena, 100, 1);
    CHECK(second == first);
    CHECK(second[0] == 0 && second[99] == 0);  // Zeroed again after reset.
    arena_destroy(&arena);
}

static void test_overflow_and_bad_alignment(void) {
    Arena arena = {0};
    CHECK(arena_init(&arena, 128) == ERR_OK);
    CHECK(arena_alloc_array(&arena, SIZE_MAX, 2, 1) == NULL);
    CHECK(arena_alloc_array(&arena, SIZE_MAX / 2 + 1, 2, 1) == NULL);
    CHECK(arena_alloc(&arena, SIZE_MAX, 1) == NULL);
    CHECK(arena_alloc(&arena, 8, 3) == NULL);  // Not a power of two.
    CHECK(arena_alloc(&arena, 8, 0) == NULL);
    CHECK(arena.used == 0);
    arena_destroy(&arena);
}

static void test_copy_str(void) {
    Arena arena = {0};
    CHECK(arena_init(&arena, 16) == ERR_OK);
    StrSlice copy = arena_copy_str(&arena, str_from_cstr("hello"));
    CHECK(copy.ptr != NULL && copy.len == 5);
    CHECK(copy.ptr[5] == '\0');
    CHECK(str_equals(copy, str_from_cstr("hello")));
    StrSlice too_big = arena_copy_str(&arena, str_from_cstr("this does not fit"));
    CHECK(too_big.ptr == NULL && too_big.len == 0);
    arena_destroy(&arena);
}

static void test_destroy_is_idempotent(void) {
    Arena arena = {0};
    CHECK(arena_init(&arena, 16) == ERR_OK);
    arena_destroy(&arena);
    CHECK(arena.base == NULL);
    arena_destroy(&arena);
    CHECK(arena_alloc(&arena, 1, 1) == NULL);
}

static void test_growable_arena_slices(void) {
    Arena arena = {0};
    CHECK(arena_init_growable(&arena, 64, 4096) == ERR_OK);
    ArenaSlice slices[128];
    for (uint32_t i = 0; i < 128; i++) {
        char buf[32];
        int n = snprintf(buf, sizeof(buf), "slice-entry-%u", (unsigned)i);
        CHECK(n > 0);
        slices[i] = arena_push_str(&arena, str_make(buf, (size_t)n));
        CHECK(arena_slice_is_valid(slices[i]));
    }
    // Growth via realloc must never invalidate previously issued ArenaSlices.
    CHECK(arena.capacity > 64 && arena.capacity <= 4096);
    for (uint32_t i = 0; i < 128; i++) {
        char expected[32];
        int n = snprintf(expected, sizeof(expected), "slice-entry-%u", (unsigned)i);
        StrSlice got = arena_slice_str(&arena, slices[i]);
        CHECK(got.len == (size_t)n && memcmp(got.ptr, expected, (size_t)n) == 0);
        CHECK(got.ptr[got.len] == '\0');
    }
    // Out-of-bounds or invalid slices return empty safely.
    CHECK(arena_slice_str(&arena, ARENA_SLICE_INVALID).len == 0);
    CHECK(arena_slice_str(&arena, (ArenaSlice){999999u, 10u}).len == 0);
    arena_reset(&arena);
    CHECK(arena.used == 0);
    arena_destroy(&arena);
}

int main(void) {
    RUN_TEST(test_init_rejects_bad_args);
    RUN_TEST(test_alloc_is_aligned_and_zeroed);
    RUN_TEST(test_exhaustion_returns_null);
    RUN_TEST(test_exact_bounds);
    RUN_TEST(test_reset_reuses_memory);
    RUN_TEST(test_overflow_and_bad_alignment);
    RUN_TEST(test_copy_str);
    RUN_TEST(test_growable_arena_slices);
    RUN_TEST(test_destroy_is_idempotent);
    return test_finish("arena");
}
