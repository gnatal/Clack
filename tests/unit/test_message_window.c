#include <stdio.h>
#include <string.h>

#include "test_util.h"
#include "ui/message_window.h"

static ChatMessageInput msg_with_id(uint64_t id, char *buf, size_t cap) {
    snprintf(buf, cap, "message %llu", (unsigned long long)id);
    ChatMessageInput m = {0};
    m.id = id;
    m.author_id = 1;
    m.author = str_from_cstr("alice");
    m.body = str_from_cstr(buf);
    return m;
}

static MwInsertResult put(MessageWindow *w, uint64_t id, MwTrimSide side) {
    char buf[48];
    ChatMessageInput m = msg_with_id(id, buf, sizeof(buf));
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
    // Strings are copied as ArenaSlices: the caller's buffer may go away.
    CHECK(str_equals(mw_msg_body(&w, &w.items[0]), str_from_cstr("message 10")));
    CHECK(str_equals(mw_msg_author(&w, &w.items[0]), str_from_cstr("alice")));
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
    // Survivors' slices were moved to the other arena intact.
    CHECK(str_equals(mw_msg_body(&w, &w.items[0]), str_from_cstr("message 251")));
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
    const MsgReaction *heart = mw_msg_reaction(&w, &w.items[0], 0);
    CHECK(w.items[0].reaction_count == 1 && heart != NULL && heart->count == 2);
    CHECK(heart != NULL && heart->is_mine && w.items[0].height == 0.0f);  // Re-measured.
    CHECK(mw_msg_reaction(&w, &w.items[0], 1) == NULL);
    CHECK(w.items[1].reaction_block == 0 && mw_msg_reaction(&w, &w.items[1], 0) == NULL);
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

// Part 22: reactions sit in a sparse pool; blocks are reused after a clear,
// after a trim drops their message, and all of them after a reset.
static void test_reaction_pool_reuse(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    CHECK(w.reaction_blocks == NULL);  // Nothing allocated until a reaction.
    for (uint64_t id = 1; id <= 3; id++) {
        CHECK(put(&w, id, MW_TRIM_OLDEST) == MW_INSERTED);
    }
    mw_add_reaction(&w, 1, str_from_cstr("heart"), 1, false);
    mw_add_reaction(&w, 3, str_from_cstr("tada"), 4, true);
    CHECK(w.reaction_block_used == 2);
    mw_clear_reactions(&w, 1, 1);
    CHECK(w.reaction_free_count == 1 && w.items[0].reaction_block == 0);
    mw_add_reaction(&w, 2, str_from_cstr("eyes"), 1, false);
    CHECK(w.reaction_block_used == 2 && w.reaction_free_count == 0);  // Reused.
    const MsgReaction *eyes = mw_msg_reaction(&w, &w.items[1], 0);
    CHECK(eyes != NULL && strcmp(eyes->name, "eyes") == 0 && eyes->count == 1);
    const MsgReaction *tada = mw_msg_reaction(&w, &w.items[2], 0);
    CHECK(tada != NULL && strcmp(tada->name, "tada") == 0 && tada->is_mine);

    // Fill past capacity so trims drop reacted messages: the pool never
    // holds more blocks than loaded messages.
    for (uint64_t id = 4; id <= 4000; id++) {
        CHECK(put(&w, id, MW_TRIM_OLDEST) == MW_INSERTED);
        mw_add_reaction(&w, id, str_from_cstr("heart"), 1, false);
    }
    CHECK(w.reaction_block_used <= MW_CAPACITY + 1u);
    size_t live = 0;
    for (size_t i = 0; i < w.count; i++) {
        if (w.items[i].reaction_block != 0) {
            live++;
            const MsgReaction *r = mw_msg_reaction(&w, &w.items[i], 0);
            CHECK(r != NULL && strcmp(r->name, "heart") == 0);
        }
    }
    CHECK(live + w.reaction_free_count == w.reaction_block_used);
    mw_reset(&w, 2);
    CHECK(w.reaction_block_used == 0 && w.reaction_free_count == 0);
    mw_destroy(&w);
}

static void test_optimistic_send_and_ack_reconcile(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    CHECK(put(&w, 10, MW_TRIM_OLDEST) == MW_INSERTED);

    // Send two optimistic messages before server ACKs arrive.
    ChatMessageInput p1 = {.author_id = 1, .author = str_from_cstr("alice"),
                           .body = str_from_cstr("first optimistic"), .sent_at_ms = 1000};
    ChatMessageInput p2 = {.author_id = 1, .author = str_from_cstr("alice"),
                           .body = str_from_cstr("second optimistic"), .sent_at_ms = 1001};
    CHECK(mw_insert_pending(&w, 1001u, &p1) == MW_INSERTED);
    CHECK(mw_insert_pending(&w, 1001u, &p1) == MW_DUPLICATE);
    CHECK(mw_insert_pending(&w, 1002u, &p2) == MW_INSERTED);
    CHECK(w.count == 3);
    CHECK(mw_last_id(&w) == 10);  // Confirmed watermark ignores pending items.
    CHECK(w.items[1].delivery == MSG_DELIVERY_PENDING && w.items[1].client_nonce == 1001u);

    // A peer's confirmed message (id 11) arrives while ours are still in flight.
    CHECK(put(&w, 11, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(w.count == 4 && w.items[1].id == 11 && mw_last_id(&w) == 11);

    // Reconcile first optimistic send -> authoritative id 12.
    CHECK(mw_reconcile_ack(&w, 1001u, 12u, 2000));
    CHECK(w.count == 4 && is_sorted(&w));
    CHECK(w.items[2].id == 12u && w.items[2].delivery == MSG_DELIVERY_CONFIRMED);
    CHECK(w.items[2].client_nonce == 0 && w.items[2].sent_at_ms == 2000);
    CHECK(str_equals(mw_msg_body(&w, &w.items[2]), str_from_cstr("first optimistic")));
    // Echoed PACKET_MESSAGE for id 12 must deduplicate cleanly.
    CHECK(put(&w, 12u, MW_TRIM_OLDEST) == MW_DUPLICATE);

    // If PACKET_MESSAGE for id 13 arrives BEFORE ACK for nonce 1002, reconcile drops duplicate.
    CHECK(put(&w, 13u, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(w.count == 5);
    CHECK(mw_reconcile_ack(&w, 1002u, 13u, 2001));
    CHECK(w.count == 4 && is_sorted(&w) && mw_last_id(&w) == 13u);

    // Pending send failure marks entry MSG_DELIVERY_FAILED.
    CHECK(mw_insert_pending(&w, 1003u, &p1) == MW_INSERTED);
    CHECK(mw_fail_pending(&w, 1003u));
    int64_t fidx = mw_find_nonce(&w, 1003u);
    CHECK(fidx >= 0 && w.items[fidx].delivery == MSG_DELIVERY_FAILED);
    mw_destroy(&w);
}

static void test_rejects_invalid(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    ChatMessageInput m = {0};
    CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_FAILED);  // id 0, empty body.
    CHECK(mw_insert(NULL, &m, MW_TRIM_OLDEST) == MW_FAILED);
    CHECK(mw_insert_pending(&w, 0, &m) == MW_FAILED);
    mw_destroy(&w);
}

int main(void) {
    RUN_TEST(test_sorted_insert_and_dedupe);
    RUN_TEST(test_contiguity_is_kept);
    RUN_TEST(test_trim_oldest_when_appending);
    RUN_TEST(test_trim_newest_when_prepending);
    RUN_TEST(test_many_trims_stay_bounded);
    RUN_TEST(test_reactions_replace_and_cap);
    RUN_TEST(test_reaction_pool_reuse);
    RUN_TEST(test_optimistic_send_and_ack_reconcile);
    RUN_TEST(test_rejects_invalid);
    return test_finish("message_window");
}
