#include <stdio.h>
#include <string.h>

#include "test_util.h"
#include "ui/message_window.h"

static ChatMessage msg_with_id(uint64_t id, char *buf, size_t cap) {
    snprintf(buf, cap, "message %llu", (unsigned long long)id);
    ChatMessage m = {0};
    m.id = id;
    m.author_id = 1;
    m.author = str_from_cstr("alice");
    m.body = str_from_cstr(buf);
    return m;
}

static MwInsertResult put(MessageWindow *w, uint64_t id, MwTrimSide side) {
    char buf[48];
    ChatMessage m = msg_with_id(id, buf, sizeof(buf));
    return mw_insert(w, &m, side);
}

static bool is_sorted(const MessageWindow *w) {
    for (size_t i = 1; i < w->count; i++) {
        if (w->items[i - 1].id >= w->items[i].id) {
            return false;
        }
    }
    return true;
}

static void test_sorted_insert_and_dedupe(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    CHECK(put(&w, 20, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(put(&w, 10, MW_TRIM_OLDEST) == MW_INSERTED);  // Out-of-order arrival.
    CHECK(put(&w, 30, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(put(&w, 20, MW_TRIM_OLDEST) == MW_DUPLICATE);
    CHECK(w.count == 3 && is_sorted(&w) && mw_first_id(&w) == 10 && mw_last_id(&w) == 30);
    CHECK(mw_find(&w, 30) == 2 && mw_find(&w, 31) == -1);
    // Strings are copied: the caller's buffer may go away.
    CHECK(str_equals(w.items[0].body, str_from_cstr("message 10")));
    mw_destroy(&w);
}

static void test_contiguity_is_kept(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    for (uint64_t id = 100; id < 110; id++) {
        CHECK(put(&w, id, MW_TRIM_OLDEST) == MW_INSERTED);
    }
    w.has_older = true;
    w.has_newer = true;
    CHECK(put(&w, 50, MW_TRIM_OLDEST) == MW_OUT_OF_RANGE);   // Would leave a gap below.
    CHECK(put(&w, 500, MW_TRIM_OLDEST) == MW_OUT_OF_RANGE);  // Would leave a gap above.
    CHECK(put(&w, 105, MW_TRIM_OLDEST) == MW_DUPLICATE);
    mw_destroy(&w);
}

static void test_trim_oldest_when_appending(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    for (uint64_t id = 1; id <= MW_CAPACITY; id++) {
        CHECK(put(&w, id, MW_TRIM_OLDEST) == MW_INSERTED);
    }
    CHECK(w.count == MW_CAPACITY && !w.has_older);
    CHECK(put(&w, MW_CAPACITY + 1, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(w.has_older && !w.has_newer);
    CHECK(w.count == MW_CAPACITY - MW_TRIM_CHUNK + 1);
    CHECK(mw_first_id(&w) == MW_TRIM_CHUNK + 1 && mw_last_id(&w) == MW_CAPACITY + 1);
    // Survivors' strings were moved to the other arena intact.
    CHECK(str_equals(w.items[0].body, str_from_cstr("message 251")));
    CHECK(is_sorted(&w));
    mw_destroy(&w);
}

static void test_trim_newest_when_prepending(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    for (uint64_t id = 2001; id <= 2000 + MW_CAPACITY; id++) {
        CHECK(put(&w, id, MW_TRIM_NEWEST) == MW_INSERTED);
    }
    CHECK(put(&w, 2000, MW_TRIM_NEWEST) == MW_INSERTED);  // Older page arriving.
    CHECK(w.has_newer && !w.has_older);
    CHECK(mw_first_id(&w) == 2000 && mw_last_id(&w) == 2000 + MW_CAPACITY - MW_TRIM_CHUNK);
    // A live message newer than the window is now refused (it is in the DB).
    CHECK(put(&w, 9999, MW_TRIM_OLDEST) == MW_OUT_OF_RANGE);
    mw_destroy(&w);
}

static void test_many_trims_stay_bounded(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    for (uint64_t id = 1; id <= 50000; id++) {
        CHECK(put(&w, id, MW_TRIM_OLDEST) == MW_INSERTED);
    }
    CHECK(w.count <= MW_CAPACITY && is_sorted(&w) && mw_last_id(&w) == 50000);
    CHECK(w.arenas[0].peak <= MW_ARENA_BYTES && w.arenas[1].peak <= MW_ARENA_BYTES);
    mw_reset(&w, 2);  // Switching channels empties it.
    CHECK(w.count == 0 && w.channel_id == 2 && !w.has_older);
    mw_destroy(&w);
}

static void test_reactions_replace_and_cap(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    CHECK(put(&w, 10, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(put(&w, 11, MW_TRIM_OLDEST) == MW_INSERTED);
    w.items[0].height = 40.0f;
    mw_add_reaction(&w, 10, str_from_cstr("heart"), 2, true);
    mw_add_reaction(&w, 10, str_from_cstr("Bad Name"), 1, false);  // Invalid: ignored.
    mw_add_reaction(&w, 99, str_from_cstr("heart"), 1, false);     // Not loaded: ignored.
    CHECK(w.items[0].reaction_count == 1 && w.items[0].reactions[0].count == 2);
    CHECK(w.items[0].reactions[0].is_mine && w.items[0].height == 0.0f);  // Re-measured.
    for (uint32_t i = 0; i < MSG_MAX_REACTIONS + 5u; i++) {
        char name[16];
        snprintf(name, sizeof(name), "r%u", (unsigned)i);
        mw_add_reaction(&w, 11, str_from_cstr(name), 1, false);
    }
    CHECK(w.items[1].reaction_count == MSG_MAX_REACTIONS);
    mw_clear_reactions(&w, 11, 11);
    CHECK(w.items[1].reaction_count == 0 && w.items[0].reaction_count == 1);
    mw_clear_reactions(&w, 0, 100);
    CHECK(w.items[0].reaction_count == 0);
    mw_destroy(&w);
}

static void test_rejects_invalid(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    ChatMessage m = {0};
    CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_FAILED);  // id 0, empty body.
    CHECK(mw_insert(NULL, &m, MW_TRIM_OLDEST) == MW_FAILED);
    mw_destroy(&w);
}

int main(void) {
    RUN_TEST(test_sorted_insert_and_dedupe);
    RUN_TEST(test_contiguity_is_kept);
    RUN_TEST(test_trim_oldest_when_appending);
    RUN_TEST(test_trim_newest_when_prepending);
    RUN_TEST(test_many_trims_stay_bounded);
    RUN_TEST(test_reactions_replace_and_cap);
    RUN_TEST(test_rejects_invalid);
    return test_finish("message_window");
}
