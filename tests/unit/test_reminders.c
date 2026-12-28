#include "platform/plat_net.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "core/str.h"
#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "net/translate.h"
#include "test_util.h"
#include "ui/model/personal/bookmarks.h"
#include "ui/model/personal/reminders.h"
#include "ui/model/text/snippet.h"

static void test_remind_command_detection(void) {
    CHECK(reminder_is_command(str_from_cstr("/remind me in 20m ping bob")));
    CHECK(reminder_is_command(str_from_cstr("  /remind in 1h test")));
    CHECK(!reminder_is_command(str_from_cstr("/reminder test")));
    CHECK(!reminder_is_command(str_from_cstr("hello /remind me in 10m")));
    CHECK(!reminder_is_command(str_from_cstr("")));
}

static void test_remind_relative_and_tomorrow(void) {
    const int64_t now_ms = 1796817600000ll;
    ReminderParsed p = {0};

    CHECK(reminder_parse_command(str_from_cstr("/remind me in 20m check CI"), now_ms, &p));
    CHECK(p.fire_at_ms == now_ms + 20ll * 60ll * 1000ll);
    CHECK(str_equals(p.text, str_from_cstr("check CI")));

    CHECK(reminder_parse_command(str_from_cstr("/remind me in 30m grab coffee"), now_ms, &p));
    CHECK(p.fire_at_ms == now_ms + 30ll * 60ll * 1000ll);
    CHECK(str_equals(p.text, str_from_cstr("grab coffee")));

    CHECK(reminder_parse_command(str_from_cstr("/remind me in 2h review diff"), now_ms, &p));
    CHECK(p.fire_at_ms == now_ms + 2ll * 3600ll * 1000ll);
    CHECK(str_equals(p.text, str_from_cstr("review diff")));

    CHECK(reminder_parse_command(str_from_cstr("/remind me tomorrow at 9am standup"), now_ms, &p));
    CHECK(p.fire_at_ms == reminder_tomorrow_9am_ms(now_ms));
    CHECK(p.fire_at_ms > now_ms);
    CHECK(str_equals(p.text, str_from_cstr("standup")));
    CHECK(reminder_parse_command(str_from_cstr("/remind tomorrow at 9am standup"), now_ms, &p));
    CHECK(p.fire_at_ms == reminder_tomorrow_9am_ms(now_ms));
}

static void check_remind_minutes(const char *input, int64_t minutes, const char *text) {
    const int64_t now_ms = 1796817600000ll;
    ReminderParsed p = {0};
    CHECK(reminder_parse_command(str_from_cstr(input), now_ms, &p));
    CHECK(p.fire_at_ms == now_ms + minutes * 60ll * 1000ll);
    CHECK(str_equals(p.text, str_from_cstr(text)));
}

static void test_remind_short_forms(void) {
    check_remind_minutes("/remind 3 give kudos", 3, "give kudos");
    check_remind_minutes("/remind me 3 give kudos", 3, "give kudos");
    check_remind_minutes("/remind in 3 give kudos", 3, "give kudos");
    check_remind_minutes("/remind 20m stretch", 20, "stretch");
    check_remind_minutes("/remind 2 hours call Ana", 120, "call Ana");

    const int64_t now_ms = 1796817600000ll;
    ReminderParsed p = {0};
    CHECK(!reminder_parse_command(str_from_cstr("/remind 2 weeks call Ana"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind 3 pm call Ana"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind 3"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind 0 nope"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind 99999999999999999999 nope"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind bob 3 nope"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind"), now_ms, &p));
}

static void test_reminders_completed_and_eviction(void) {
    static ReminderTable table;
    memset(&table, 0, sizeof(table));
    for (uint32_t i = 0; i < REMINDERS_MAX_COUNT; i++) {
        CHECK(reminders_evictable_id(&table) == 0);
        ReminderItem item = {.id = i + 1u, .fire_at_ms = 1000ll + (int64_t)i, .created_at_ms = 1, .text = "x"};
        CHECK(reminders_add(&table, &item));
    }
    CHECK(reminders_count_by_status(&table, REMINDER_COMPLETED) == 0);
    CHECK(reminders_evictable_id(&table) == 0);
    CHECK(reminders_complete(&table, 9u));
    CHECK(reminders_complete(&table, 5u));
    CHECK(reminders_count_by_status(&table, REMINDER_COMPLETED) == 2u);
    CHECK(reminders_count_active(&table) == REMINDERS_MAX_COUNT - 2u);
    CHECK(reminders_evictable_id(&table) == 5u);
    CHECK(reminders_archive(&table, 20u));
    CHECK(!reminders_archive(&table, 9999u));
    CHECK(reminders_count_by_status(&table, REMINDER_ARCHIVED) == 1u);
    CHECK(reminders_count_active(&table) == REMINDERS_MAX_COUNT - 3u);
    CHECK(reminders_evictable_id(&table) == 20u);
    CHECK(reminders_check_due(&table, 1000000ll) == REMINDERS_MAX_COUNT - 3u);
    CHECK(reminders_find(&table, 20u)->status == REMINDER_ARCHIVED);

    static uint8_t plain[PERSONAL_SYNC_MAX_PLAIN_BYTES];
    static BookmarkTable bookmarks;
    static BookmarkTable bookmarks_out;
    static ReminderTable synced;
    size_t len = 0;
    CHECK(personal_sync_encode(&bookmarks, &table, plain, sizeof(plain), &len) == ERR_OK);
    CHECK(personal_sync_decode(bytes_make(plain, len), &bookmarks_out, &synced) == ERR_OK);
    CHECK(reminders_find(&synced, 20u)->status == REMINDER_ARCHIVED);

    CHECK(reminders_restore(&table, 20u));
    CHECK(!reminders_restore(&table, 20u));
    CHECK(!reminders_restore(&table, 5u));
    CHECK(!reminders_restore(&table, 1u));
    CHECK(!reminders_restore(&table, 9999u));
    CHECK(!reminders_restore(&table, 0u));
    CHECK(!reminders_restore(NULL, 20u));
    CHECK(reminders_find(&table, 20u)->status == REMINDER_PENDING);
    CHECK(reminders_count_by_status(&table, REMINDER_ARCHIVED) == 0u);
    CHECK(reminders_count_active(&table) == REMINDERS_MAX_COUNT - 2u);
    CHECK(reminders_evictable_id(&table) == 5u);
    CHECK(reminders_next_fire_wall_ms(&table) == 1019ll);
    CHECK(reminders_check_due(&table, 1000000ll) == 1u);
    CHECK(reminders_find(&table, 20u)->status == REMINDER_DUE);

    CHECK(personal_sync_encode(&bookmarks, &table, plain, sizeof(plain), &len) == ERR_OK);
    CHECK(personal_sync_decode(bytes_make(plain, len), &bookmarks_out, &synced) == ERR_OK);
    CHECK(reminders_find(&synced, 20u)->status == REMINDER_DUE);

    CHECK(reminders_remove(&table, 5u));
    CHECK(reminders_evictable_id(&table) == 0);
}

static void test_remind_iso_datetime(void) {
    const int64_t now_ms = 1796817600000ll;
    time_t fut_sec = (time_t)(now_ms / 1000ll + 2 * 86400);
    struct tm tm_fut = {0};
    CHECK(localtime_r(&fut_sec, &tm_fut) != NULL);

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "/remind me %04d-%02d-%02d 15:30 ship release",
             tm_fut.tm_year + 1900, tm_fut.tm_mon + 1, tm_fut.tm_mday);

    ReminderParsed p = {0};
    CHECK(reminder_parse_command(str_from_cstr(cmd), now_ms, &p));
    CHECK(p.fire_at_ms > now_ms);
    CHECK(str_equals(p.text, str_from_cstr("ship release")));
}

static void test_remind_rejects_overflow_and_invalid(void) {
    const int64_t now_ms = 1796817600000ll;
    ReminderParsed p = {0};

    CHECK(!reminder_parse_command(str_from_cstr("/remind me in 20m"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind me in 0m nope"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind me in -5m past"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind me in 400d too far"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind me in 999999999999999999m overflow"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind me 2020-01-01 10:00 past date"), now_ms, &p));
    CHECK(!reminder_parse_command(str_from_cstr("/remind me 2027-13-40 99:99 bad cal"), now_ms, &p));

    char big[REMINDER_MAX_TEXT_BYTES + 64u];
    memset(big, 'a', sizeof(big));
    memcpy(big, "/remind me in 10m ", 18);
    big[sizeof(big) - 1u] = '\0';
    CHECK(!reminder_parse_command(str_from_cstr(big), now_ms, &p));

    const char bad_utf8[] = "/remind me in 10m \xFF\xFE bad";
    CHECK(!reminder_parse_command(str_make(bad_utf8, sizeof(bad_utf8) - 1u), now_ms, &p));
}

static void test_personal_sync_and_aead_roundtrip(void) {
    BookmarkTable bm = {0};
    ReminderTable rem = {0};

    BookmarkItem b1 = {
        .channel_id = 10u,
        .message_id = 200u,
        .author_id = 7u,
        .saved_at_ms = 1700000000123ll,
        .status = BOOKMARK_IN_PROGRESS,
    };
    snprintf(b1.preview, sizeof(b1.preview), "Follow up on API spec");
    BookmarkItem b2 = {
        .channel_id = 11u,
        .message_id = 201u,
        .author_id = 8u,
        .saved_at_ms = 1700000000456ll,
        .status = BOOKMARK_COMPLETED,
    };
    snprintf(b2.preview, sizeof(b2.preview), "Deploy script");
    CHECK(bookmarks_upsert(&bm, &b1));
    CHECK(bookmarks_upsert(&bm, &b2));

    ReminderItem r1 = {
        .id = 99u,
        .channel_id = 10u,
        .message_id = 200u,
        .fire_at_ms = 1700005000000ll,
        .created_at_ms = 1700000000123ll,
        .status = REMINDER_PENDING,
    };
    snprintf(r1.text, sizeof(r1.text), "Check PR");
    CHECK(reminders_upsert(&rem, &r1));

    uint8_t plain[4096];
    size_t plain_len = 0;
    CHECK(personal_sync_encode(&bm, &rem, plain, sizeof(plain), &plain_len) == ERR_OK);
    CHECK(plain_len > 0);

    E2eeIdentity id = {0};
    CHECK(e2ee_identity_generate(&id) == ERR_OK);
    uint8_t sealed[4096];
    size_t sealed_len = 0;
    CHECK(e2ee_personal_seal(&id, 42u, 3u, bytes_make(plain, plain_len),
                             sealed, sizeof(sealed), &sealed_len) == ERR_OK);
    CHECK(sealed_len == plain_len + E2EE_PERSONAL_OVERHEAD);

    uint8_t opened[4096];
    size_t opened_len = 0;
    CHECK(e2ee_personal_open(&id, 42u, 4u, bytes_make(sealed, sealed_len),
                             opened, sizeof(opened), &opened_len) == ERR_CRYPTO);
    CHECK(e2ee_personal_open(&id, 99u, 3u, bytes_make(sealed, sealed_len),
                             opened, sizeof(opened), &opened_len) == ERR_CRYPTO);

    sealed[sealed_len - 1u] ^= 0x01u;
    CHECK(e2ee_personal_open(&id, 42u, 3u, bytes_make(sealed, sealed_len),
                             opened, sizeof(opened), &opened_len) == ERR_CRYPTO);
    sealed[sealed_len - 1u] ^= 0x01u;

    CHECK(e2ee_personal_open(&id, 42u, 3u, bytes_make(sealed, sealed_len),
                             opened, sizeof(opened), &opened_len) == ERR_OK);
    BookmarkTable bm_out = {0};
    ReminderTable rem_out = {0};
    CHECK(personal_sync_decode(bytes_make(opened, opened_len), &bm_out, &rem_out) == ERR_OK);
    CHECK(bm_out.count == 2u && bm_out.items[0].message_id == 200u);
    CHECK(bm_out.items[1].status == BOOKMARK_COMPLETED);
    CHECK(rem_out.count == 1u && strcmp(rem_out.items[0].text, "Check PR") == 0);
    crypto_wipe(&id, sizeof(id));
}

static void test_snippets_quote_and_forward(void) {
    char cap[256];
    size_t cap_len = 0;
    CHECK(snippet_format_caption(SYNTAX_LANG_PY, 42u, str_from_cstr("parser helper"),
                                 cap, sizeof(cap), &cap_len) == ERR_OK);
    SnippetMeta meta = {0};
    CHECK(snippet_parse_caption(str_make(cap, cap_len), &meta));
    CHECK(meta.lang == SYNTAX_LANG_PY);
    CHECK(meta.line_count == 42u);
    CHECK(strcmp(meta.title, "parser helper") == 0);
    CHECK(!snippet_parse_caption(str_from_cstr("normal chat message"), &meta));

    char fname[64];
    snippet_make_filename(str_from_cstr("../bad path!.py"), SYNTAX_LANG_C, fname, sizeof(fname));
    CHECK(strchr(fname, '/') == NULL && strstr(fname, "..") == NULL);

    char out[512];
    size_t qlen = prod_format_quote(str_from_cstr("alice"), str_from_cstr("line1\nline2"),
                                    out, sizeof(out));
    CHECK(qlen > 0 && strstr(out, "> *alice*:") != NULL && strstr(out, "> line2") != NULL);

    size_t flen = prod_format_forward(str_from_cstr("general"), str_from_cstr("bob"),
                                      str_from_cstr("see attached"), str_from_cstr("notes.txt"),
                                      out, sizeof(out));
    CHECK(flen > 0 && strstr(out, "Forwarded from") != NULL && strstr(out, "notes.txt") != NULL);
}

static void test_translate_validation(void) {
    UnfurlParsedUrl u = {0};
    CHECK(translate_validate_url(str_from_cstr("http://127.0.0.1:5000/translate"), &u));
    CHECK(!u.is_https && u.port == 5000u && strcmp(u.host, "127.0.0.1") == 0);
    CHECK(!translate_validate_url(str_from_cstr("file:///etc/passwd"), &u));
    CHECK(!translate_validate_url(str_from_cstr("ftp://example.com/t"), &u));
    CHECK(!translate_validate_url(str_from_cstr("https://"), &u));

    struct sockaddr_in sa4 = {0};
    sa4.sin_family = AF_INET;
    sa4.sin_port = htons(5000);
    CHECK(inet_pton(AF_INET, "127.0.0.1", &sa4.sin_addr) == 1);
    CHECK(translate_sockaddr_is_allowed((const struct sockaddr *)&sa4));
    CHECK(inet_pton(AF_INET, "169.254.169.254", &sa4.sin_addr) == 1);
    CHECK(!translate_sockaddr_is_allowed((const struct sockaddr *)&sa4));
    CHECK(inet_pton(AF_INET, "0.0.0.0", &sa4.sin_addr) == 1);
    CHECK(!translate_sockaddr_is_allowed((const struct sockaddr *)&sa4));
    CHECK(inet_pton(AF_INET, "224.0.0.1", &sa4.sin_addr) == 1);
    CHECK(!translate_sockaddr_is_allowed((const struct sockaddr *)&sa4));

    struct sockaddr_in6 sa6 = {0};
    sa6.sin6_family = AF_INET6;
    CHECK(inet_pton(AF_INET6, "fe80::1", &sa6.sin6_addr) == 1);
    CHECK(!translate_sockaddr_is_allowed((const struct sockaddr *)&sa6));
    CHECK(inet_pton(AF_INET6, "::1", &sa6.sin6_addr) == 1);
    CHECK(translate_sockaddr_is_allowed((const struct sockaddr *)&sa6));

    CHECK(translate_lang_is_valid(str_from_cstr("en")));
    CHECK(translate_lang_is_valid(str_from_cstr("pt-BR")));
    CHECK(!translate_lang_is_valid(str_from_cstr("")));
    CHECK(!translate_lang_is_valid(str_from_cstr("en\"bad")));

    char json[512];
    size_t jlen = 0;
    CHECK(translate_build_request_json(str_from_cstr("hello \"world\"\nline2"),
                                       str_from_cstr("es"), json, sizeof(json), &jlen) == ERR_OK);
    CHECK(strstr(json, "\"target\":\"es\"") != NULL);
    CHECK(strstr(json, "\\\"world\\\"") != NULL);

    char text_out[256];
    size_t tlen = 0;
    CHECK(translate_parse_response_json(
        str_from_cstr("{\"translatedText\":\"Hola \\\"mundo\\\"\"}"),
        text_out, sizeof(text_out), &tlen));
    CHECK(strcmp(text_out, "Hola \"mundo\"") == 0);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_remind_command_detection);
    RUN_TEST(test_remind_relative_and_tomorrow);
    RUN_TEST(test_remind_short_forms);
    RUN_TEST(test_reminders_completed_and_eviction);
    RUN_TEST(test_remind_iso_datetime);
    RUN_TEST(test_remind_rejects_overflow_and_invalid);
    RUN_TEST(test_personal_sync_and_aead_roundtrip);
    RUN_TEST(test_snippets_quote_and_forward);
    RUN_TEST(test_translate_validation);
    return test_finish("reminders");
}
