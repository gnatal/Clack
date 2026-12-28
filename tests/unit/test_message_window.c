#include <stdio.h>
#include <string.h>

#include "core/card.h"
#include "test_util.h"
#include "ui/model/tables/message_window.h"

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
    CHECK(put(&w, 10, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(put(&w, 30, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(put(&w, 20, MW_TRIM_OLDEST) == MW_DUPLICATE);
    CHECK(w.count == 3 && is_sorted(&w) && mw_first_id(&w) == 10 && mw_last_id(&w) == 30);
    CHECK(mw_find(&w, 30) == 2 && mw_find(&w, 31) == -1);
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
    CHECK(put(&w, 50, MW_TRIM_OLDEST) == MW_OUT_OF_RANGE);
    CHECK(put(&w, 500, MW_TRIM_OLDEST) == MW_OUT_OF_RANGE);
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
    CHECK(put(&w, 2000, MW_TRIM_NEWEST) == MW_INSERTED);
    CHECK(w.has_newer && !w.has_older);
    CHECK(mw_first_id(&w) == 2000 && mw_last_id(&w) == 2000 + MW_CAPACITY - MW_TRIM_CHUNK);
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
    mw_reset(&w, 2);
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
    mw_add_reaction(&w, 10, str_from_cstr("Bad Name"), 1, false);
    mw_add_reaction(&w, 99, str_from_cstr("heart"), 1, false);
    const MsgReaction *heart = mw_msg_reaction(&w, &w.items[0], 0);
    CHECK(w.items[0].reaction_count == 1 && heart != NULL && heart->count == 2);
    CHECK(heart != NULL && heart->is_mine && w.items[0].height == 0.0f);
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

static void test_reaction_pool_reuse(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    CHECK(w.reaction_blocks == NULL);
    for (uint64_t id = 1; id <= 3; id++) {
        CHECK(put(&w, id, MW_TRIM_OLDEST) == MW_INSERTED);
    }
    mw_add_reaction(&w, 1, str_from_cstr("heart"), 1, false);
    mw_add_reaction(&w, 3, str_from_cstr("tada"), 4, true);
    CHECK(w.reaction_block_used == 2);
    mw_clear_reactions(&w, 1, 1);
    CHECK(w.reaction_free_count == 1 && w.items[0].reaction_block == 0);
    mw_add_reaction(&w, 2, str_from_cstr("eyes"), 1, false);
    CHECK(w.reaction_block_used == 2 && w.reaction_free_count == 0);
    const MsgReaction *eyes = mw_msg_reaction(&w, &w.items[1], 0);
    CHECK(eyes != NULL && strcmp(eyes->name, "eyes") == 0 && eyes->count == 1);
    const MsgReaction *tada = mw_msg_reaction(&w, &w.items[2], 0);
    CHECK(tada != NULL && strcmp(tada->name, "tada") == 0 && tada->is_mine);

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

    ChatMessageInput p1 = {.author_id = 1, .author = str_from_cstr("alice"),
                           .body = str_from_cstr("first optimistic"), .sent_at_ms = 1000};
    ChatMessageInput p2 = {.author_id = 1, .author = str_from_cstr("alice"),
                           .body = str_from_cstr("second optimistic"), .sent_at_ms = 1001};
    CHECK(mw_insert_pending(&w, 1001u, &p1) == MW_INSERTED);
    CHECK(mw_insert_pending(&w, 1001u, &p1) == MW_DUPLICATE);
    CHECK(mw_insert_pending(&w, 1002u, &p2) == MW_INSERTED);
    CHECK(w.count == 3);
    CHECK(mw_last_id(&w) == 10);
    CHECK(w.items[1].delivery == MSG_DELIVERY_PENDING && w.items[1].client_nonce == 1001u);

    CHECK(put(&w, 11, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(w.count == 4 && w.items[1].id == 11 && mw_last_id(&w) == 11);

    CHECK(mw_reconcile_ack(&w, 1001u, 12u, 2000));
    CHECK(w.count == 4 && is_sorted(&w));
    CHECK(w.items[2].id == 12u && w.items[2].delivery == MSG_DELIVERY_CONFIRMED);
    CHECK(w.items[2].client_nonce == 0 && w.items[2].sent_at_ms == 2000);
    CHECK(str_equals(mw_msg_body(&w, &w.items[2]), str_from_cstr("first optimistic")));
    CHECK(put(&w, 12u, MW_TRIM_OLDEST) == MW_DUPLICATE);

    CHECK(put(&w, 13u, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(w.count == 5);
    CHECK(mw_reconcile_ack(&w, 1002u, 13u, 2001));
    CHECK(w.count == 4 && is_sorted(&w) && mw_last_id(&w) == 13u);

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
    CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_FAILED);
    CHECK(mw_insert(NULL, &m, MW_TRIM_OLDEST) == MW_FAILED);
    CHECK(mw_insert_pending(&w, 0, &m) == MW_FAILED);
    mw_destroy(&w);
}

static void test_cards_are_kept_apart_from_the_text(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 1);
    const char *json = "{\"title\":\"T\"}";
    char body[128];
    int n = snprintf(body, sizeof(body), "fallback%s%s", CARD_MARKER, json);
    ChatMessageInput m = {.id = 1, .author_id = 1, .author = str_from_cstr("bot"), .body = str_make(body, (size_t)n)};
    CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(put(&w, 2, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(str_equals(mw_msg_body(&w, &w.items[0]), str_from_cstr("fallback")));
    CHECK(str_equals(mw_msg_card(&w, &w.items[0]), str_from_cstr(json)));
    CHECK(mw_msg_card(&w, &w.items[1]).len == 0);
    for (uint64_t id = 3; id <= MW_CAPACITY; id++) {
        CHECK(put(&w, id, MW_TRIM_NEWEST) == MW_INSERTED);
    }
    CHECK(put(&w, MW_CAPACITY + 1u, MW_TRIM_NEWEST) == MW_OUT_OF_RANGE);
    CHECK(w.count < MW_CAPACITY && str_equals(mw_msg_card(&w, &w.items[0]), str_from_cstr(json)));
    CHECK(mw_apply_delete(&w, 1) && mw_msg_card(&w, &w.items[0]).len == 0);
    mw_destroy(&w);
}

static void test_attachment_pool_reuse(void) {
    MessageWindow w;
    CHECK(mw_init(&w) == ERR_OK);
    CHECK(w.attachments == NULL);
    CHECK(put(&w, 1, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(w.attachments == NULL);
    CHECK(mw_msg_attachment(&w, &w.items[0]) == NULL);

    Attachment att = {.kind = ATTACH_KIND_FILE, .size = 42u};
    CHECK(attachment_set_name(&att, str_from_cstr("doc.txt")));
    ChatMessageInput in = {
        .id = 2,
        .author_id = 1,
        .author = str_from_cstr("alice"),
        .body = str_from_cstr("see file"),
        .has_attachment = true,
        .attachment = att,
    };
    CHECK(mw_insert(&w, &in, MW_TRIM_OLDEST) == MW_INSERTED);
    const Attachment *got = mw_msg_attachment(&w, &w.items[1]);
    CHECK(got != NULL && got->size == 42u && strcmp(got->name, "doc.txt") == 0);
    CHECK(w.attachment_used == 1u);

    CHECK(mw_apply_delete(&w, 2));
    CHECK(mw_msg_attachment(&w, &w.items[1]) == NULL);
    CHECK(w.attachment_free_count == 1u);

    in.id = 3;
    in.attachment.size = 99u;
    CHECK(mw_insert(&w, &in, MW_TRIM_OLDEST) == MW_INSERTED);
    CHECK(w.attachment_used == 1u && w.attachment_free_count == 0u);
    got = mw_msg_attachment(&w, &w.items[2]);
    CHECK(got != NULL && got->size == 99u);
    mw_destroy(&w);
}

static void test_replace_updates_body_attachment_and_preserves_state(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);

    ChatMessageInput locked = {
        .id = 10,
        .author_id = 1,
        .author = str_from_cstr("alice"),
        .body = str_from_cstr("[E2EE message locked: sender's identity key changed]"),
        .sent_at_ms = 1000,
    };
    CHECK(mw_insert(&w, &locked, MW_TRIM_OLDEST) == MW_INSERTED);
    mw_add_reaction(&w, 10, str_from_cstr("thumbsup"), 2u, true);
    w.items[0].height = 42.0f;
    w.items[0].height_width = 500.0f;

    ChatMessageInput wrong_author = locked;
    wrong_author.author_id = 2;
    wrong_author.body = str_from_cstr("forged");
    CHECK(!mw_replace(&w, &wrong_author));

    Attachment att = {.kind = ATTACH_KIND_FILE, .size = 77u};
    CHECK(attachment_set_name(&att, str_from_cstr("report.pdf")));
    ChatMessageInput unlocked = locked;
    unlocked.body = str_from_cstr("actual decrypted text");
    unlocked.has_attachment = true;
    unlocked.attachment = att;
    CHECK(mw_replace(&w, &unlocked));
    CHECK(str_equals(mw_msg_body(&w, &w.items[0]), str_from_cstr("actual decrypted text")));
    CHECK(w.items[0].height == 0.0f && w.items[0].height_width == 0.0f);
    CHECK(w.items[0].reaction_count == 1u);
    const Attachment *got = mw_msg_attachment(&w, &w.items[0]);
    CHECK(got != NULL && got->size == 77u && strcmp(got->name, "report.pdf") == 0);

    CHECK(mw_apply_edit(&w, 10, str_from_cstr("edited text"), 2000));
    CHECK(!mw_replace(&w, &unlocked));
    CHECK(str_equals(mw_msg_body(&w, &w.items[0]), str_from_cstr("edited text")));

    CHECK(mw_apply_delete(&w, 10));
    CHECK(!mw_replace(&w, &unlocked));
    mw_destroy(&w);
}

int main(void) {
    RUN_TEST(test_cards_are_kept_apart_from_the_text);
    RUN_TEST(test_replace_updates_body_attachment_and_preserves_state);
    RUN_TEST(test_sorted_insert_and_dedupe);
    RUN_TEST(test_contiguity_is_kept);
    RUN_TEST(test_trim_oldest_when_appending);
    RUN_TEST(test_trim_newest_when_prepending);
    RUN_TEST(test_many_trims_stay_bounded);
    RUN_TEST(test_reactions_replace_and_cap);
    RUN_TEST(test_reaction_pool_reuse);
    RUN_TEST(test_attachment_pool_reuse);
    RUN_TEST(test_optimistic_send_and_ack_reconcile);
    RUN_TEST(test_rejects_invalid);
    return test_finish("message_window");
}
