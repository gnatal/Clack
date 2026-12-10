// Part 15 unit tests: Do Not Disturb (snooze + quiet hours), "HH:MM"
// parsing, keyword alerts and the per-message notification decision
// (ui/notify_rules.h).

#include <string.h>

#include "core/str.h"
#include "test_util.h"
#include "ui/mentions.h"
#include "ui/notify_rules.h"

#define MIN_OF(h, m) ((int32_t)((h) * 60 + (m)))

static void test_quiet_hours_same_day(void) {
    // 13:00-14:00: start inclusive, end exclusive.
    CHECK(!dnd_quiet_hours_contain(780, 840, MIN_OF(12, 59)));
    CHECK(dnd_quiet_hours_contain(780, 840, MIN_OF(13, 0)));
    CHECK(dnd_quiet_hours_contain(780, 840, MIN_OF(13, 59)));
    CHECK(!dnd_quiet_hours_contain(780, 840, MIN_OF(14, 0)));
}

static void test_quiet_hours_overnight(void) {
    // 22:00-08:00 spans midnight.
    uint16_t start = (uint16_t)MIN_OF(22, 0);
    uint16_t end = (uint16_t)MIN_OF(8, 0);
    CHECK(!dnd_quiet_hours_contain(start, end, MIN_OF(21, 59)));
    CHECK(dnd_quiet_hours_contain(start, end, MIN_OF(22, 0)));
    CHECK(dnd_quiet_hours_contain(start, end, MIN_OF(23, 59)));
    CHECK(dnd_quiet_hours_contain(start, end, MIN_OF(0, 0)));
    CHECK(dnd_quiet_hours_contain(start, end, MIN_OF(7, 59)));
    CHECK(!dnd_quiet_hours_contain(start, end, MIN_OF(8, 0)));
    CHECK(!dnd_quiet_hours_contain(start, end, MIN_OF(12, 0)));
}

static void test_quiet_hours_edges(void) {
    // Equal start and end is an empty window, never a whole day.
    CHECK(!dnd_quiet_hours_contain(600, 600, 600));
    // Out-of-range input is never quiet (and never reads past a table).
    CHECK(!dnd_quiet_hours_contain(1440, 60, 30));
    CHECK(!dnd_quiet_hours_contain(0, 1440, 30));
    CHECK(!dnd_quiet_hours_contain(0, 60, -1));
    CHECK(!dnd_quiet_hours_contain(0, 60, 1440));
}

static void test_dnd_is_active(void) {
    DndSchedule dnd = {0};
    CHECK(!dnd_is_active(&dnd, 1000, MIN_OF(23, 0)));
    CHECK(!dnd_is_active(NULL, 1000, 0));
    // Snooze: active until the deadline, then over.
    dnd.snooze_until_ms = 5000;
    CHECK(dnd_is_active(&dnd, 4999, MIN_OF(12, 0)));
    CHECK(!dnd_is_active(&dnd, 5000, MIN_OF(12, 0)));
    // Quiet hours only when enabled.
    dnd.snooze_until_ms = 0;
    dnd.quiet_start_min = (uint16_t)MIN_OF(22, 0);
    dnd.quiet_end_min = (uint16_t)MIN_OF(8, 0);
    CHECK(!dnd_is_active(&dnd, 0, MIN_OF(23, 0)));
    dnd.has_quiet_hours = true;
    CHECK(dnd_is_active(&dnd, 0, MIN_OF(23, 0)));
    CHECK(!dnd_is_active(&dnd, 0, MIN_OF(9, 0)));
}

static void test_parse_time(void) {
    uint16_t minute = 0;
    CHECK(dnd_parse_time(str_from_cstr("22:00"), &minute) && minute == 1320u);
    CHECK(dnd_parse_time(str_from_cstr("8:05"), &minute) && minute == 485u);
    CHECK(dnd_parse_time(str_from_cstr("00:00"), &minute) && minute == 0u);
    CHECK(dnd_parse_time(str_from_cstr("23:59"), &minute) && minute == 1439u);
    CHECK(!dnd_parse_time(str_from_cstr("24:00"), &minute));
    CHECK(!dnd_parse_time(str_from_cstr("12:60"), &minute));
    CHECK(!dnd_parse_time(str_from_cstr("1200"), &minute));
    CHECK(!dnd_parse_time(str_from_cstr("12:0"), &minute));
    CHECK(!dnd_parse_time(str_from_cstr("ab:cd"), &minute));
    CHECK(!dnd_parse_time(str_from_cstr(" 9:00"), &minute));
    CHECK(!dnd_parse_time(str_from_cstr(""), &minute));
}

static void test_keywords(void) {
    KeywordList list = {0};
    CHECK(keyword_list_parse(str_from_cstr(" Deploy , outage,,deploy, on call "), &list));
    CHECK(list.count == 3u);  // Trimmed, lowered, empties and duplicates dropped.
    CHECK(strcmp(list.words[0], "deploy") == 0);
    CHECK(strcmp(list.words[2], "on call") == 0);
    CHECK(keyword_list_matches(&list, str_from_cstr("DEPLOY at 5")));
    CHECK(keyword_list_matches(&list, str_from_cstr("who is on call?")));
    CHECK(keyword_list_matches(&list, str_from_cstr("(outage)")));
    CHECK(!keyword_list_matches(&list, str_from_cstr("redeployed")));  // Word boundaries.
    CHECK(!keyword_list_matches(&list, str_from_cstr("outages")));
    CHECK(keyword_list_parse(str_from_cstr(""), &list) && list.count == 0u);
    CHECK(!keyword_list_matches(&list, str_from_cstr("deploy")));

    char too_long[NOTIFY_MAX_KEYWORD_BYTES + 2];
    memset(too_long, 'x', sizeof(too_long));
    CHECK(!keyword_list_parse(str_make(too_long, sizeof(too_long)), &list));
    char many[256];
    size_t n = 0;
    for (uint32_t i = 0; i <= NOTIFY_MAX_KEYWORDS; i++) {
        many[n++] = (char)('a' + (char)(i % 26u));
        many[n++] = (char)('a' + (char)(i / 26u));
        many[n++] = ',';
    }
    CHECK(!keyword_list_parse(str_make(many, n), &list));          // 17 keywords.
    CHECK(!keyword_list_parse(str_from_cstr("bad\xff"), &list));   // Not UTF-8.
}

static NotifyInput base_input(void) {
    NotifyInput in = {0};
    in.is_fresh = true;
    in.desktop_enabled = true;
    in.sounds_enabled = true;
    return in;
}

static void test_decide_levels(void) {
    NotifyInput in = base_input();
    // A plain channel message: default is mentions-only.
    NotifyDecision d = notify_decide(&in);
    CHECK(!d.counts_as_mention && !d.should_alert && !d.should_sound);
    // A mention alerts with sound.
    in.mention_hits = MENTION_HIT_DIRECT;
    d = notify_decide(&in);
    CHECK(d.counts_as_mention && d.should_alert && d.should_sound);
    // A DM alerts by default, without a mention.
    in = base_input();
    in.is_dm = true;
    d = notify_decide(&in);
    CHECK(d.counts_as_mention && d.should_alert);
    // "Every message" on a channel alerts but is not a mention.
    in = base_input();
    in.level = NOTIFY_LEVEL_ALL;
    d = notify_decide(&in);
    CHECK(!d.counts_as_mention && d.should_alert);
    // "Nothing" silences even a direct mention (it still counts).
    in.level = NOTIFY_LEVEL_NOTHING;
    in.mention_hits = MENTION_HIT_DIRECT;
    d = notify_decide(&in);
    CHECK(d.counts_as_mention && !d.should_alert);
    // @channel under "Nothing" is neither.
    in.mention_hits = MENTION_HIT_BROADCAST;
    d = notify_decide(&in);
    CHECK(!d.counts_as_mention && !d.should_alert);
    CHECK(notify_effective_level(NOTIFY_LEVEL_DEFAULT, true) == NOTIFY_LEVEL_ALL);
    CHECK(notify_effective_level(NOTIFY_LEVEL_DEFAULT, false) == NOTIFY_LEVEL_MENTIONS);
    CHECK(notify_effective_level(NOTIFY_LEVEL_NOTHING, true) == NOTIFY_LEVEL_NOTHING);
}

static void test_decide_mute_and_dnd(void) {
    NotifyInput in = base_input();
    in.is_muted = true;
    in.mention_hits = MENTION_HIT_BROADCAST;
    NotifyDecision d = notify_decide(&in);
    CHECK(!d.counts_as_mention && !d.should_alert);  // A muted channel ignores @channel.
    in.mention_hits = MENTION_HIT_GROUP;
    d = notify_decide(&in);
    CHECK(d.counts_as_mention && d.should_alert);    // Personal mentions break through a mute.
    in = base_input();
    in.is_keyword = true;
    in.is_dnd = true;
    d = notify_decide(&in);
    CHECK(d.counts_as_mention && !d.should_alert && !d.should_sound);  // DND: counted, silent.
}

static void test_decide_suppressions(void) {
    NotifyInput in = base_input();
    in.mention_hits = MENTION_HIT_DIRECT;
    in.is_own_message = true;
    NotifyDecision d = notify_decide(&in);
    CHECK(!d.counts_as_mention && !d.should_alert);
    in.is_own_message = false;
    in.is_viewing = true;
    d = notify_decide(&in);
    CHECK(d.counts_as_mention && !d.should_alert);  // Already on screen.
    in.is_viewing = false;
    in.is_fresh = false;
    d = notify_decide(&in);
    CHECK(d.counts_as_mention && !d.should_alert);  // History being synced.
    in.is_fresh = true;
    in.desktop_enabled = false;
    d = notify_decide(&in);
    CHECK(!d.should_alert && !d.should_sound);
    in.desktop_enabled = true;
    in.sounds_enabled = false;
    d = notify_decide(&in);
    CHECK(d.should_alert && !d.should_sound);
    CHECK(!notify_decide(NULL).should_alert);
}

int main(void) {
    RUN_TEST(test_quiet_hours_same_day);
    RUN_TEST(test_quiet_hours_overnight);
    RUN_TEST(test_quiet_hours_edges);
    RUN_TEST(test_dnd_is_active);
    RUN_TEST(test_parse_time);
    RUN_TEST(test_keywords);
    RUN_TEST(test_decide_levels);
    RUN_TEST(test_decide_mute_and_dnd);
    RUN_TEST(test_decide_suppressions);
    return test_finish("dnd_schedule");
}
