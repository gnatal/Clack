// LRU texture table (Part 3 memory test): scrolling past 100 high-resolution
// images keeps texture memory within budget, and once they are off screen
// for a while every texture is released (memory back to the baseline).
//
// "Textures" here are real heap buffers of width * height * 4 bytes, freed
// by the callback, so ASan's leak checker also verifies the accounting.

#include <stdlib.h>
#include <string.h>

#include "ui/media_table.h"
#include "test_util.h"

#define IMAGE_W 3840u
#define IMAGE_H 2160u
#define IMAGE_BYTES ((size_t)IMAGE_W * IMAGE_H * 4u)
#define IMAGE_COUNT 100u
#define VISIBLE     3u
#define BUDGET      ((size_t)96u * 1024u * 1024u)

typedef struct {
    size_t live_buffers;
    size_t live_bytes;
    size_t peak_bytes;
} FakeGpu;

static void fake_free(void *texture, void *userdata) {
    FakeGpu *gpu = userdata;
    free(texture);
    gpu->live_buffers--;
    gpu->live_bytes -= IMAGE_BYTES;
}

static void *fake_alloc(FakeGpu *gpu) {
    void *buffer = malloc(IMAGE_BYTES);
    if (buffer != NULL) {
        memset(buffer, 0x7F, 64);  // Touch it like an upload would.
        gpu->live_buffers++;
        gpu->live_bytes += IMAGE_BYTES;
        if (gpu->live_bytes > gpu->peak_bytes) {
            gpu->peak_bytes = gpu->live_bytes;
        }
    }
    return buffer;
}

static Attachment make_image(uint32_t n) {
    Attachment att = {0};
    att.sha256[0] = (uint8_t)(n & 0xFFu);
    att.sha256[1] = (uint8_t)(n >> 8);
    att.sha256[31] = 0xAB;
    att.size = 1000u + n;
    att.kind = ATTACH_KIND_IMAGE;
    return att;
}

static void test_scroll_past_100_images(void) {
    FakeGpu gpu = {0};
    MediaTable table = {0};
    CHECK(media_table_init(&table, BUDGET, fake_free, &gpu) == ERR_OK);
    uint64_t now_ms = 0;
    // One frame per scroll step; VISIBLE consecutive images on screen.
    for (uint32_t top = 0; top + VISIBLE <= IMAGE_COUNT; top++) {
        media_table_begin_frame(&table);
        now_ms += 16;
        for (uint32_t i = top; i < top + VISIBLE; i++) {
            Attachment att = make_image(i);
            MediaEntry *entry = media_table_get(&table, &att);
            CHECK(entry != NULL);
            if (entry == NULL) {
                continue;
            }
            media_table_touch(&table, entry, now_ms);
            if (entry->texture == NULL) {
                media_table_set_texture(&table, entry, fake_alloc(&gpu), IMAGE_W, IMAGE_H);
            }
            CHECK(entry->texture != NULL && entry->state == MEDIA_ENTRY_READY);
        }
        // On-screen textures are never evicted, so the bound is budget OR
        // what is visible, whichever is larger (plus the one just added).
        size_t bound = BUDGET + IMAGE_BYTES;
        CHECK(table.texture_bytes <= bound);
        CHECK(gpu.live_bytes == table.texture_bytes);
    }
    CHECK(gpu.peak_bytes <= BUDGET + IMAGE_BYTES);
    // Scroll away from the images and wait: everything is released.
    media_table_begin_frame(&table);
    media_table_trim(&table, now_ms + 60000u, 30000u);
    CHECK(table.texture_bytes == 0);
    CHECK(gpu.live_buffers == 0 && gpu.live_bytes == 0);
    CHECK(media_table_texture_count(&table) == 0);
    media_table_destroy(&table);
}

static void test_evicted_entry_reloads(void) {
    FakeGpu gpu = {0};
    MediaTable table = {0};
    // Budget for two images: the third evicts the least recently drawn.
    CHECK(media_table_init(&table, 2u * IMAGE_BYTES, fake_free, &gpu) == ERR_OK);
    MediaEntry *e[3] = {NULL, NULL, NULL};
    for (uint32_t i = 0; i < 3; i++) {
        media_table_begin_frame(&table);
        Attachment att = make_image(i);
        e[i] = media_table_get(&table, &att);
        media_table_touch(&table, e[i], i);
        media_table_set_texture(&table, e[i], fake_alloc(&gpu), IMAGE_W, IMAGE_H);
    }
    CHECK(e[0]->texture == NULL && e[0]->state == MEDIA_ENTRY_NONE);  // Will be reloaded.
    CHECK(e[1]->texture != NULL && e[2]->texture != NULL);
    CHECK(gpu.live_buffers == 2);
    media_table_destroy(&table);
    CHECK(gpu.live_buffers == 0);
}

static void test_visible_textures_survive_over_budget(void) {
    FakeGpu gpu = {0};
    MediaTable table = {0};
    CHECK(media_table_init(&table, IMAGE_BYTES, fake_free, &gpu) == ERR_OK);
    media_table_begin_frame(&table);
    MediaEntry *a = NULL;
    MediaEntry *b = NULL;
    Attachment att_a = make_image(1);
    Attachment att_b = make_image(2);
    a = media_table_get(&table, &att_a);
    b = media_table_get(&table, &att_b);
    media_table_touch(&table, a, 0);
    media_table_touch(&table, b, 0);
    media_table_set_texture(&table, a, fake_alloc(&gpu), IMAGE_W, IMAGE_H);
    media_table_set_texture(&table, b, fake_alloc(&gpu), IMAGE_W, IMAGE_H);
    CHECK(a->texture != NULL && b->texture != NULL);  // Both on screen.
    media_table_begin_frame(&table);
    media_table_touch(&table, b, 1);
    media_table_trim(&table, 100000u, 1000u);
    CHECK(a->texture == NULL && b->texture != NULL);
    media_table_destroy(&table);
    CHECK(gpu.live_buffers == 0);
}

static void test_busy_entries_are_not_recycled(void) {
    MediaTable table = {0};
    CHECK(media_table_init(&table, BUDGET, NULL, NULL) == ERR_OK);
    for (uint32_t i = 0; i < MEDIA_TABLE_CAPACITY; i++) {
        Attachment att = make_image(i);
        MediaEntry *entry = media_table_get(&table, &att);
        CHECK(entry != NULL);
        if (entry != NULL) {
            entry->state = MEDIA_ENTRY_FETCHING;
        }
    }
    media_table_begin_frame(&table);
    Attachment extra = make_image(MEDIA_TABLE_CAPACITY + 5u);
    CHECK(media_table_get(&table, &extra) == NULL);  // All in flight.
    Attachment first = make_image(0);
    media_table_find(&table, first.sha256)->state = MEDIA_ENTRY_READY;
    MediaEntry *recycled = media_table_get(&table, &extra);
    CHECK(recycled != NULL && attachment_sha_equal(recycled->sha256, extra.sha256));
    CHECK(media_table_find(&table, first.sha256) == NULL);
    media_table_destroy(&table);
}

int main(void) {
    RUN_TEST(test_scroll_past_100_images);
    RUN_TEST(test_evicted_entry_reloads);
    RUN_TEST(test_visible_textures_survive_over_budget);
    RUN_TEST(test_busy_entries_are_not_recycled);
    return test_finish("test_media_table");
}
