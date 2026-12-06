#include <string.h>

#include "test_util.h"
#include "ui/directory.h"

static void test_users_sorted_and_upserted(void) {
    Directory dir = {0};
    CHECK(dir_init(&dir) == ERR_OK);
    CHECK(dir_upsert_user(&dir, 30, str_from_cstr("carol"), false) == ERR_OK);
    CHECK(dir_upsert_user(&dir, 10, str_from_cstr("alice"), true) == ERR_OK);
    CHECK(dir_upsert_user(&dir, 20, str_from_cstr("bob"), false) == ERR_OK);
    CHECK(dir.user_count == 3 && dir.users[0].id == 10 && dir.users[2].id == 30);
    CHECK(dir_upsert_user(&dir, 20, str_from_cstr("bob"), true) == ERR_OK);  // Presence update.
    CHECK(dir.user_count == 3 && dir_find_user(&dir, 20)->is_online);
    CHECK(dir_find_user(&dir, 99) == NULL);
    CHECK(dir_upsert_user(&dir, 0, str_from_cstr("zero"), false) == ERR_INVALID_ARG);
    dir_destroy(&dir);
}

static void test_channels_sorted_by_name_and_keep_state(void) {
    Directory dir = {0};
    CHECK(dir_init(&dir) == ERR_OK);
    DirChannel *ch = NULL;
    CHECK(dir_upsert_channel(&dir, 5, str_from_cstr("random"), &ch) == ERR_OK);
    ch->unread_count = 7;
    ch->sync = CHANNEL_SYNC_IN_FLIGHT;
    CHECK(dir_upsert_channel(&dir, 1, str_from_cstr("general"), NULL) == ERR_OK);
    CHECK(dir_upsert_channel(&dir, 9, str_from_cstr("dev"), NULL) == ERR_OK);
    CHECK(strcmp(dir.channels[0].name, "dev") == 0 && strcmp(dir.channels[2].name, "random") == 0);
    // Re-announcing a channel must not reset its counters or sync state.
    CHECK(dir_upsert_channel(&dir, 5, str_from_cstr("random"), &ch) == ERR_OK);
    CHECK(ch->unread_count == 7 && ch->sync == CHANNEL_SYNC_IN_FLIGHT);
    CHECK(dir_upsert_channel(&dir, 5, str_from_cstr("aaa"), &ch) == ERR_OK);  // Rename re-sorts.
    CHECK(dir_channel_index(&dir, 5) == 0 && ch->unread_count == 7);
    dir_destroy(&dir);
}

static void test_members_by_channel(void) {
    Directory dir = {0};
    CHECK(dir_init(&dir) == ERR_OK);
    CHECK(dir_add_member(&dir, 2, 7) == ERR_OK);
    CHECK(dir_add_member(&dir, 1, 9) == ERR_OK);
    CHECK(dir_add_member(&dir, 2, 3) == ERR_OK);
    CHECK(dir_add_member(&dir, 2, 7) == ERR_OK);  // Duplicate ignored.
    size_t first = 0;
    CHECK(dir_channel_members(&dir, 2, &first) == 2);
    CHECK(dir.members[first].user_id == 3 && dir.members[first + 1].user_id == 7);
    CHECK(dir_channel_members(&dir, 1, &first) == 1);
    CHECK(dir_channel_members(&dir, 4, &first) == 0);
    dir_destroy(&dir);
}

int main(void) {
    RUN_TEST(test_users_sorted_and_upserted);
    RUN_TEST(test_channels_sorted_by_name_and_keep_state);
    RUN_TEST(test_members_by_channel);
    return test_finish("directory");
}
