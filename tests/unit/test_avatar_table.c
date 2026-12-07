// The UI's avatar texture table (Part 5): keyed by content digest, so a
// changed avatar is a new entry and an unchanged one is never reloaded.

#include <string.h>

#include "test_util.h"
#include "ui/avatar_table.h"

static int g_freed = 0;

static void count_free(void *texture, void *userdata) {
    (void)texture;
    (void)userdata;
    g_freed++;
}

static AvatarRef ref_of(uint8_t fill, uint64_t size) {
    AvatarRef ref = {.size = size};
    memset(ref.sha256, fill, sizeof(ref.sha256));
    return ref;
}

static void test_same_digest_same_entry(void) {
    AvatarTable table = {0};
    CHECK(avatar_table_init(&table, count_free, NULL) == ERR_OK);
    AvatarRef a = ref_of(1, 100);
    AvatarEntry *entry = avatar_table_get(&table, &a);
    CHECK(entry != NULL && entry->state == AVATAR_STATE_NONE);
    static int tex = 0;
    avatar_table_set_texture(&table, entry, &tex);
    CHECK(entry->state == AVATAR_STATE_READY);
    // Asking again (another user with the same picture, or a profile update
    // that kept it) returns the loaded entry: nothing to fetch.
    CHECK(avatar_table_get(&table, &a) == entry && entry->texture == &tex);
    CHECK(avatar_table_find_const(&table, a.sha256) == entry);

    // A new digest is a new, unloaded entry; the old one stays until recycled.
    AvatarRef b = ref_of(2, 100);
    AvatarEntry *other = avatar_table_get(&table, &b);
    CHECK(other != NULL && other != entry && other->state == AVATAR_STATE_NONE);
    CHECK(avatar_table_find(&table, a.sha256) == entry);

    AvatarRef bad = ref_of(3, 0);  // Invalid refs are refused.
    CHECK(avatar_table_get(&table, &bad) == NULL);
    g_freed = 0;
    avatar_table_destroy(&table);
    CHECK(g_freed == 1 && table.items == NULL);
}

static void test_full_table_recycles_least_recent(void) {
    AvatarTable table = {0};
    CHECK(avatar_table_init(&table, count_free, NULL) == ERR_OK);
    static int textures[AVATAR_TABLE_CAPACITY];
    for (uint32_t i = 0; i < AVATAR_TABLE_CAPACITY; i++) {
        avatar_table_begin_frame(&table);
        AvatarRef ref = ref_of(0, 1);
        memcpy(ref.sha256, &i, sizeof(i));
        AvatarEntry *e = avatar_table_get(&table, &ref);
        CHECK(e != NULL);
        avatar_table_set_texture(&table, e, &textures[i]);
    }
    avatar_table_begin_frame(&table);
    g_freed = 0;
    AvatarRef extra = ref_of(0xEE, 5);
    AvatarEntry *e = avatar_table_get(&table, &extra);
    CHECK(e != NULL && g_freed == 1);  // The oldest (i = 0) was recycled.
    AvatarRef first = ref_of(0, 1);
    uint32_t zero = 0;
    memcpy(first.sha256, &zero, sizeof(zero));
    CHECK(avatar_table_find(&table, first.sha256) == NULL);

    // When every entry was drawn this frame, nothing is evicted.
    for (uint32_t i = 0; i < AVATAR_TABLE_CAPACITY; i++) {
        avatar_table_touch(&table, &table.items[i]);
    }
    AvatarRef another = ref_of(0xEF, 5);
    CHECK(avatar_table_get(&table, &another) == NULL);
    avatar_table_destroy(&table);
}

int main(void) {
    RUN_TEST(test_same_digest_same_entry);
    RUN_TEST(test_full_table_recycles_least_recent);
    return test_finish("avatar_table");
}
