// Part 14A: "New messages" divider, mark-unread cursor math, unread channel
// cycling, plus the pure typing / pins / receipts tables behind them.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "test_util.h"
#include "ui/message_window.h"
#include "ui/pins.h"
#include "ui/receipts.h"
#include "ui/typing.h"
#include "ui/unread.h"

#define SELF  1u
#define PEER  2u

static void put(MessageWindow *w, uint64_t id, uint64_t author_id) {
    char body[32];
    snprintf(body, sizeof(body), "message %llu", (unsigned long long)id);
    ChatMessageInput m = {0};
    m.id = id;
    m.author_id = author_id;
    m.author = str_from_cstr(author_id == SELF ? "me" : "peer");
    m.body = str_from_cstr(body);
    CHECK(mw_insert(w, &m, MW_TRIM_OLDEST) == MW_INSERTED);
}

static void test_divider_index(void) {
    MessageWindow w = {0};
    CHECK(mw_init(&w) == ERR_OK);
    mw_reset(&w, 5);
    put(&w, 10, PEER);
    put(&w, 11, PEER);
    put(&w, 12, SELF);
    put(&w, 13, PEER);

    CHECK(unread_divider_index(&w, 10, SELF) == 1);       // Above id 11.
    CHECK(unread_divider_index(&w, 11, SELF) == 3);       // Own message 12 skipped.
    CHECK(unread_divider_index(&w, 13, SELF) == UNREAD_NO_DIVIDER);  // All read.
    CHECK(unread_divider_index(&w, 0, SELF) == 0);         // Nothing read yet.

    // The first unread lies above the loaded slice: no divider in the window.
    w.has_older = true;
    CHECK(unread_divider_index(&w, 5, SELF) == UNREAD_NO_DIVIDER);
    CHECK(unread_divider_index(&w, 9, SELF) == 0);         // Watermark + 1 == first id.

    // Only our own messages after the watermark: no divider.
    w.has_older = false;
    mw_reset(&w, 5);
    put(&w, 20, PEER);
    put(&w, 21, SELF);
    CHECK(unread_divider_index(&w, 20, SELF) == UNREAD_NO_DIVIDER);

    // Pending (unconfirmed) rows never carry the divider.
    char nonce_body[] = "pending";
    ChatMessageInput pending = {0};
    pending.author_id = PEER;
    pending.author = str_from_cstr("peer");
    pending.body = str_from_cstr(nonce_body);
    CHECK(mw_insert_pending(&w, 99, &pending) == MW_INSERTED);
    CHECK(unread_divider_index(&w, 21, SELF) == UNREAD_NO_DIVIDER);

    CHECK(unread_divider_index(NULL, 0, SELF) == UNREAD_NO_DIVIDER);
    mw_destroy(&w);
}

static void test_mark_unread_cursor(void) {
    CHECK(unread_cursor_for_mark_unread(42) == 41);
    CHECK(unread_cursor_for_mark_unread(1) == 0);
    CHECK(unread_cursor_for_mark_unread(0) == 0);
}

static void test_divider_above(void) {
    CHECK(unread_divider_is_above(3, 4));
    CHECK(!unread_divider_is_above(4, 4));
    CHECK(!unread_divider_is_above(UNREAD_NO_DIVIDER, 100));
}

static void test_cycle_unread_channels(void) {
    const uint32_t counts[] = {0, 3, 0, 1, 0};
    CHECK(unread_next_channel(counts, 5, 1, true) == 3);
    CHECK(unread_next_channel(counts, 5, 3, true) == 1);   // Wraps.
    CHECK(unread_next_channel(counts, 5, 3, false) == 1);
    CHECK(unread_next_channel(counts, 5, 1, false) == 3);  // Wraps backward.
    CHECK(unread_next_channel(counts, 5, 0, true) == 1);
    CHECK(unread_next_channel(counts, 5, 0, false) == 3);
    CHECK(unread_next_channel(counts, 5, SIZE_MAX, true) == 1);
    CHECK(unread_next_channel(counts, 5, SIZE_MAX, false) == 3);

    const uint32_t only_current[] = {0, 5, 0};
    CHECK(unread_next_channel(only_current, 3, 1, true) == SIZE_MAX);  // Skips current.
    const uint32_t none[] = {0, 0};
    CHECK(unread_next_channel(none, 2, 0, true) == SIZE_MAX);
    CHECK(unread_next_channel(NULL, 0, SIZE_MAX, true) == SIZE_MAX);
}

static void test_typing_table(void) {
    TypingTable t = {0};
    typing_clear(&t);
    CHECK(typing_next_deadline(&t) == -1);

    typing_on_peer(&t, 5, PEER, 1000);
    typing_on_peer(&t, 5, 3, 2000);
    uint64_t users[4] = {0};
    CHECK(typing_users_in(&t, 5, users, 4) == 2);
    CHECK(typing_users_in(&t, 6, users, 4) == 0);
    CHECK(typing_next_deadline(&t) == 1000 + TYPING_EXPIRE_MS);

    CHECK(!typing_expire(&t, 5999));
    CHECK(typing_expire(&t, 6000));  // PEER expires after 5 s.
    CHECK(typing_users_in(&t, 5, users, 4) == 1 && users[0] == 3);

    CHECK(typing_on_message(&t, 5, 3));  // Posting clears immediately.
    CHECK(typing_users_in(&t, 5, users, 4) == 0);

    // Own throttle: at most once per 3 s per channel; sending resets it.
    CHECK(typing_should_send(&t, 5, 10000));
    CHECK(!typing_should_send(&t, 5, 12999));
    CHECK(typing_should_send(&t, 5, 13000));
    CHECK(typing_should_send(&t, 6, 13001));  // New channel.
    typing_on_own_send(&t);
    CHECK(typing_should_send(&t, 6, 13002));

    // Flooding peers cannot grow the table past its cap.
    for (uint64_t u = 10; u < 10 + 3 * TYPING_MAX_ENTRIES; u++) {
        typing_on_peer(&t, 7, u, (int64_t)u);
    }
    CHECK(t.count == TYPING_MAX_ENTRIES);
}

static void test_typing_line(void) {
    char out[TYPING_LINE_BYTES];
    const char *one[] = {"Ana"};
    const char *two[] = {"Ana", "Bo"};
    const char *three[] = {"Ana", "Bo", "Cy"};
    const char *four[] = {"Ana", "Bo", "Cy", "Di"};
    typing_format_line(one, 1, out, sizeof(out));
    CHECK(strcmp(out, "Ana is typing…") == 0);
    typing_format_line(two, 2, out, sizeof(out));
    CHECK(strcmp(out, "Ana and Bo are typing…") == 0);
    typing_format_line(three, 3, out, sizeof(out));
    CHECK(strcmp(out, "Ana, Bo and Cy are typing…") == 0);
    typing_format_line(four, 4, out, sizeof(out));
    CHECK(strcmp(out, "Several people are typing…") == 0);
    CHECK(typing_format_line(one, 0, out, sizeof(out)) == 0 && out[0] == '\0');

    // Truncation never splits a multi-byte UTF-8 sequence.
    const char *accent[] = {"\xC3\xA9\xC3\xA9\xC3\xA9"};  // "ééé"
    size_t len = typing_format_line(accent, 1, out, 4);   // Room for 3 bytes.
    CHECK(len == 2 && memcmp(out, "\xC3\xA9", 3) == 0);
}

static void test_pins_table(void) {
    static PinTable t;
    pins_clear(&t);
    PinEntry a = {.channel_id = 5, .message_id = 10, .pinned_by = PEER, .pinned_at_ms = 100};
    PinEntry b = {.channel_id = 5, .message_id = 11, .pinned_by = PEER, .pinned_at_ms = 200};
    PinEntry c = {.channel_id = 6, .message_id = 12, .pinned_by = PEER, .pinned_at_ms = 300};
    CHECK(pins_apply(&t, &a, true));
    CHECK(pins_apply(&t, &b, true));
    CHECK(pins_apply(&t, &c, true));
    pins_apply(&t, &a, true);  // Re-applying an existing pin does not add a row.
    CHECK(pins_count_in(&t, 5) == 2);
    CHECK(pins_contains(&t, 5, 10) && !pins_contains(&t, 6, 10));

    PinEntry list[4];
    CHECK(pins_list(&t, 5, list, 4) == 2);
    CHECK(list[0].message_id == 11 && list[1].message_id == 10);  // Newest pin first.

    CHECK(pins_apply(&t, &a, false));
    CHECK(!pins_apply(&t, &a, false));
    CHECK(!pins_contains(&t, 5, 10));
    pins_clear_channel(&t, 5);
    CHECK(pins_count_in(&t, 5) == 0 && pins_count_in(&t, 6) == 1);
}

static void test_receipts_table(void) {
    static ReceiptTable t;
    receipts_clear(&t);
    ReceiptEntry peer = {.channel_id = 5, .user_id = PEER, .last_read_id = 20, .read_at_ms = 1};
    ReceiptEntry self = {.channel_id = 5, .user_id = SELF, .last_read_id = 30, .read_at_ms = 1};
    ReceiptEntry other = {.channel_id = 5, .user_id = 3, .last_read_id = 15, .read_at_ms = 1};
    CHECK(receipts_apply(&t, &peer));
    CHECK(receipts_apply(&t, &self));
    CHECK(receipts_apply(&t, &other));

    uint64_t users[4] = {0};
    CHECK(receipts_seen_by(&t, 5, 20, SELF, users, 4) == 1 && users[0] == PEER);  // Self excluded.
    CHECK(receipts_seen_by(&t, 5, 15, SELF, users, 4) == 2);
    CHECK(receipts_seen_by(&t, 5, 21, SELF, users, 4) == 0);
    CHECK(receipts_seen_by(&t, 6, 1, SELF, users, 4) == 0);

    // Mark unread moves a cursor backward; the newer value replaces the old.
    peer.last_read_id = 10;
    CHECK(receipts_apply(&t, &peer));
    CHECK(receipts_seen_by(&t, 5, 15, SELF, users, 4) == 1 && users[0] == 3);

    receipts_remove(&t, 5, 3);
    CHECK(receipts_seen_by(&t, 5, 15, SELF, users, 4) == 0);
}

int main(void) {
    RUN_TEST(test_divider_index);
    RUN_TEST(test_mark_unread_cursor);
    RUN_TEST(test_divider_above);
    RUN_TEST(test_cycle_unread_channels);
    RUN_TEST(test_typing_table);
    RUN_TEST(test_typing_line);
    RUN_TEST(test_pins_table);
    RUN_TEST(test_receipts_table);
    return test_finish("unread_divider");
}
