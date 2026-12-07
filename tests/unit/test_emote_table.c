// Custom emote registry: name lookup, refusal of duplicates and invalid
// names, texture budget eviction and animation timing.

#include <stdio.h>
#include <string.h>

#include "ui/emote_table.h"
#include "test_util.h"

static int g_freed = 0;

static void fake_free(void *texture, void *userdata) {
    (void)texture;
    (void)userdata;
    g_freed++;
}

static void sha_of(uint8_t out[ATTACH_SHA256_BYTES], uint8_t seed) {
    memset(out, seed, ATTACH_SHA256_BYTES);
}

static void test_add_and_find(void) {
    EmoteTable t;
    CHECK(emote_table_init(&t, EMOTE_TABLE_BUDGET_BYTES, fake_free, NULL) == ERR_OK);
    uint8_t sha[ATTACH_SHA256_BYTES];
    sha_of(sha, 1);
    CHECK(emote_table_add(&t, 1, str_from_cstr("party_parrot"), sha, 1000, 5) == ERR_OK);
    CHECK(emote_table_add(&t, 1, str_from_cstr("party_parrot"), sha, 1000, 5) == ERR_OK);  // Repeat.
    CHECK(t.count == 1);
    CHECK(emote_table_add(&t, 2, str_from_cstr("party_parrot"), sha, 1000, 5) == ERR_ALREADY_EXISTS);
    CHECK(emote_table_add(&t, 3, str_from_cstr("smile"), sha, 1000, 5) == ERR_INVALID_ARG);
    CHECK(emote_table_add(&t, 3, str_from_cstr("BAD"), sha, 1000, 5) == ERR_INVALID_ARG);
    CHECK(emote_table_add(&t, 3, str_from_cstr("big"), sha, EMOTE_MAX_BYTES + 1u, 5) == ERR_INVALID_ARG);
    CHECK(emote_table_find(&t, str_from_cstr("party_parrot")) == 0);
    CHECK(emote_table_find(&t, str_from_cstr("nope")) == -1);
    CHECK(emote_table_find_sha(&t, sha) == emote_table_at(&t, 0));
    emote_table_destroy(&t);
}

static void test_capacity(void) {
    EmoteTable t;
    CHECK(emote_table_init(&t, EMOTE_TABLE_BUDGET_BYTES, fake_free, NULL) == ERR_OK);
    uint8_t sha[ATTACH_SHA256_BYTES];
    sha_of(sha, 2);
    char name[16];
    for (uint32_t i = 0; i < EMOTE_MAX_COUNT; i++) {
        int len = snprintf(name, sizeof name, "e%u", i);
        CHECK(emote_table_add(&t, i + 1u, str_make(name, (size_t)len), sha, 10, 1) == ERR_OK);
    }
    CHECK(emote_table_add(&t, 99999, str_from_cstr("onemore"), sha, 10, 1) == ERR_LIMIT_REACHED);
    for (uint32_t i = 0; i < EMOTE_MAX_COUNT; i += 37u) {
        int len = snprintf(name, sizeof name, "e%u", i);
        CHECK(emote_table_find(&t, str_make(name, (size_t)len)) == (int32_t)i);
    }
    emote_table_destroy(&t);
}

static void test_budget_eviction(void) {
    EmoteTable t;
    size_t one = 64u * 64u * 4u;  // One still frame.
    CHECK(emote_table_init(&t, one * 2u, fake_free, NULL) == ERR_OK);
    uint8_t sha[ATTACH_SHA256_BYTES];
    sha_of(sha, 3);
    CHECK(emote_table_add(&t, 1, str_from_cstr("a1"), sha, 10, 1) == ERR_OK);
    CHECK(emote_table_add(&t, 2, str_from_cstr("a2"), sha, 10, 1) == ERR_OK);
    CHECK(emote_table_add(&t, 3, str_from_cstr("a3"), sha, 10, 1) == ERR_OK);
    uint16_t delay = 0;
    int dummy[3];
    g_freed = 0;
    emote_table_set_texture(&t, emote_table_at(&t, 0), &dummy[0], 64, 1, &delay);
    emote_table_begin_frame(&t);
    emote_table_set_texture(&t, emote_table_at(&t, 1), &dummy[1], 64, 1, &delay);
    emote_table_begin_frame(&t);
    emote_table_touch(&t, emote_table_at(&t, 0));
    emote_table_set_texture(&t, emote_table_at(&t, 2), &dummy[2], 64, 1, &delay);
    // Over budget: the least recently drawn (a2) goes, a1 (drawn now) stays.
    CHECK(g_freed == 1);
    CHECK(emote_table_at(&t, 1)->texture == NULL && emote_table_at(&t, 1)->state == EMOTE_STATE_NONE);
    CHECK(emote_table_at(&t, 0)->texture != NULL);
    CHECK(t.texture_bytes == one * 2u);
    emote_table_destroy(&t);
    CHECK(g_freed == 3);
}

static void test_animation_frames(void) {
    Emote e = {0};
    e.frame_count = 3;
    e.delays_ms[0] = 100;
    e.delays_ms[1] = 50;
    e.delays_ms[2] = 150;
    e.total_ms = 300;
    uint32_t wait = 0;
    CHECK(emote_frame_at(&e, 0, &wait) == 0 && wait == 100);
    CHECK(emote_frame_at(&e, 120, &wait) == 1 && wait == 30);
    CHECK(emote_frame_at(&e, 299, &wait) == 2 && wait == 1);
    CHECK(emote_frame_at(&e, 300, &wait) == 0);
    Emote still = {0};
    still.frame_count = 1;
    CHECK(emote_frame_at(&still, 12345, &wait) == 0 && wait == UINT32_MAX);
}

int main(void) {
    RUN_TEST(test_add_and_find);
    RUN_TEST(test_capacity);
    RUN_TEST(test_budget_eviction);
    RUN_TEST(test_animation_frames);
    return test_finish("emote_table");
}
