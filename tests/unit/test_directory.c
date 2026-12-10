#include <string.h>

#include "test_util.h"
#include "ui/directory.h"

static void test_users_sorted_and_upserted(void) {
    Directory dir = {0};
    CHECK(dir_init(&dir) == ERR_OK);
    CHECK(dir_upsert_user(&dir, 30, str_from_cstr("carol"), PROTO_PRESENCE_OFFLINE) == ERR_OK);
    CHECK(dir_upsert_user(&dir, 10, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    CHECK(dir_upsert_user(&dir, 20, str_from_cstr("bob"), PROTO_PRESENCE_OFFLINE) == ERR_OK);
    CHECK(dir.user_count == 3 && dir.users[0].id == 10 && dir.users[2].id == 30);
    CHECK(dir_upsert_user(&dir, 20, str_from_cstr("bob"), PROTO_PRESENCE_ONLINE) == ERR_OK);  // Presence update.
    CHECK(dir.user_count == 3 && dir_find_user(&dir, 20)->is_online);
    CHECK(dir_find_user(&dir, 99) == NULL);
    CHECK(dir_upsert_user(&dir, 0, str_from_cstr("zero"), PROTO_PRESENCE_OFFLINE) == ERR_INVALID_ARG);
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

static void test_dms_are_separate_from_channels(void) {
    Directory dir = {0};
    CHECK(dir_init(&dir) == ERR_OK);
    DirChannel *ch = NULL;
    CHECK(dir_upsert_channel(&dir, 1, str_from_cstr("general"), NULL) == ERR_OK);
    CHECK(dir_upsert_dm(&dir, 7, 42, &ch) == ERR_OK);
    ch->unread_count = 3;
    CHECK(dir_channel_index(&dir, 7) == 0);  // DMs sort before named channels.
    CHECK(dir_find_dm(&dir, 42) != NULL && dir_find_dm(&dir, 42)->id == 7);
    CHECK(dir_find_dm(&dir, 43) == NULL && dir_find_dm(&dir, 0) == NULL);
    // Re-announcing keeps the counters.
    CHECK(dir_upsert_dm(&dir, 7, 42, &ch) == ERR_OK && ch->unread_count == 3 && dir.channel_count == 2);
    // A channel and a DM never turn into each other.
    CHECK(dir_upsert_dm(&dir, 1, 42, NULL) == ERR_INVALID_ARG);
    CHECK(dir_upsert_channel(&dir, 7, str_from_cstr("sneaky"), NULL) == ERR_INVALID_ARG);
    CHECK(dir_find_channel(&dir, 7)->dm_peer_id == 42 && dir_find_channel(&dir, 1)->dm_peer_id == 0);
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

static DirProfile profile_of(uint64_t id, uint64_t rev, const char *name, uint8_t avatar_fill) {
    DirProfile p = {.user_id = id, .revision = rev, .display_name = str_from_cstr(name)};
    if (avatar_fill != 0) {
        p.avatar.has_avatar = true;
        p.avatar.small.size = 10;
        p.avatar.large.size = 20;
        memset(p.avatar.small.sha256, avatar_fill, sizeof(p.avatar.small.sha256));
        memset(p.avatar.large.sha256, avatar_fill, sizeof(p.avatar.large.sha256));
    }
    return p;
}

// Profiles apply only forward, and report what changed so the app refetches
// an avatar only when its digest changed.
static void test_profiles_and_change_flags(void) {
    Directory dir = {0};
    CHECK(dir_init(&dir) == ERR_OK);
    CHECK(dir_upsert_user(&dir, 5, str_from_cstr("alice"), PROTO_PRESENCE_ONLINE) == ERR_OK);
    DirUser *alice = dir_find_user(&dir, 5);
    CHECK(strcmp(dir_user_label(alice), "alice") == 0);  // No display name yet.

    uint32_t change = 0;
    DirProfile p = profile_of(5, 2, "Alice", 0x11);
    CHECK(dir_set_profile(&dir, &p, &change) == ERR_OK);
    CHECK(change == (DIR_PROFILE_TEXT_CHANGED | DIR_PROFILE_AVATAR_CHANGED));
    CHECK(strcmp(dir_user_label(alice), "Alice") == 0 && alice->profile_rev == 2);

    p = profile_of(5, 3, "Alice", 0x11);
    p.status = str_from_cstr("busy");
    CHECK(dir_set_profile(&dir, &p, &change) == ERR_OK && change == DIR_PROFILE_TEXT_CHANGED);

    p = profile_of(5, 4, "Alice", 0x22);
    p.status = str_from_cstr("busy");
    CHECK(dir_set_profile(&dir, &p, &change) == ERR_OK && change == DIR_PROFILE_AVATAR_CHANGED);

    p = profile_of(5, 3, "Stale", 0x33);  // Older revision: ignored.
    CHECK(dir_set_profile(&dir, &p, &change) == ERR_OK && change == DIR_PROFILE_UNCHANGED);
    CHECK(strcmp(alice->display_name, "Alice") == 0 && alice->avatar.small.sha256[0] == 0x22);

    // A presence update keeps the profile.
    CHECK(dir_upsert_user(&dir, 5, str_from_cstr("alice"), PROTO_PRESENCE_OFFLINE) == ERR_OK);
    CHECK(alice->profile_rev == 4 && strcmp(alice->status, "busy") == 0);

    p = profile_of(99, 2, "Ghost", 0);
    CHECK(dir_set_profile(&dir, &p, &change) == ERR_NOT_FOUND);
    p = profile_of(5, 9, "x", 0x44);
    p.avatar.large.size = 0;  // Invalid pair.
    CHECK(dir_set_profile(&dir, &p, &change) == ERR_INVALID_ARG && alice->profile_rev == 4);
    dir_destroy(&dir);
}

int main(void) {
    RUN_TEST(test_users_sorted_and_upserted);
    RUN_TEST(test_channels_sorted_by_name_and_keep_state);
    RUN_TEST(test_dms_are_separate_from_channels);
    RUN_TEST(test_members_by_channel);
    RUN_TEST(test_profiles_and_change_flags);
    return test_finish("directory");
}
