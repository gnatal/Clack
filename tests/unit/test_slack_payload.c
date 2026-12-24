#include <string.h>

#include "core/card.h"
#include "features/apps/slack_payload.h"
#include "test_util.h"

static char g_out[8193];
static size_t g_len;

static ErrCode convert(const char *json) {
    g_len = 0;
    memset(g_out, 0, sizeof(g_out));
    return slack_payload_to_body(str_from_cstr(json), g_out, sizeof(g_out), &g_len);
}

static bool to_card(StrSlice *fallback, Card *card) {
    StrSlice json = {0};
    return card_split_body(str_make(g_out, g_len), fallback, &json) && card_parse(json, card) == ERR_OK;
}

static void test_plain_text(void) {
    CHECK(convert("{\"text\":\"Build &lt;42&gt; <https://ci.example.com|passed> &amp; <https://x.example>\"}") == ERR_OK);
    CHECK(strcmp(g_out, "Build <42> passed (https://ci.example.com) & https://x.example") == 0);
    CHECK(convert("{\"text\":\"a < b and <unclosed\"}") == ERR_OK);
    CHECK(strcmp(g_out, "a < b and <unclosed") == 0);
}

static void test_attachment_becomes_card(void) {
    CHECK(convert("{\"text\":\"CI\",\"attachments\":[{\"color\":\"danger\",\"title\":\"Build 7\","
                  "\"title_link\":\"https://ci.example.com/7\",\"text\":\"failed\","
                  "\"fields\":[{\"title\":\"Branch\",\"value\":\"main\",\"short\":true}]}]}") == ERR_OK);
    Card card;
    StrSlice fallback = {0};
    CHECK(to_card(&fallback, &card));
    CHECK(str_equals(fallback, str_from_cstr("CI")));
    CHECK(card.status == CARD_STATUS_DANGER && strcmp(card.title, "Build 7") == 0 && card.field_count == 1);
    CHECK(strcmp(card.url, "https://ci.example.com/7") == 0 && strcmp(card.fields[0].value, "main") == 0);
}

static void test_blocks_become_card(void) {
    CHECK(convert("{\"blocks\":[{\"type\":\"header\",\"text\":{\"type\":\"plain_text\",\"text\":\"Release\"}},"
                  "{\"type\":\"section\",\"text\":{\"type\":\"mrkdwn\",\"text\":\"v2 is out\"},"
                  "\"fields\":[{\"type\":\"mrkdwn\",\"text\":\"*Tag:*\\nv2.0\"}]},"
                  "{\"type\":\"actions\",\"elements\":[{\"type\":\"button\",\"text\":{\"type\":\"plain_text\","
                  "\"text\":\"Notes\"},\"url\":\"https://example.com/n\"},{\"type\":\"button\",\"action_id\":\"ack me\","
                  "\"value\":\"1\",\"text\":{\"type\":\"plain_text\",\"text\":\"Ack\"}}]}]}") == ERR_OK);
    Card card;
    StrSlice fallback = {0};
    CHECK(to_card(&fallback, &card));
    CHECK(str_equals(fallback, str_from_cstr("Release")));
    CHECK(strcmp(card.fields[0].name, "Tag") == 0 && strcmp(card.fields[0].value, "v2.0") == 0);
    CHECK(card.action_count == 2 && card.actions[0].kind == CARD_ACTION_LINK);
    CHECK(card.actions[1].kind == CARD_ACTION_BUTTON && strcmp(card.actions[1].id, "ack_me") == 0);
}

static void test_native_card(void) {
    CHECK(convert("{\"text\":\"f\",\"card\":{\"title\":\"T\",\"status\":\"info\"}}") == ERR_OK);
    Card card;
    StrSlice fallback = {0};
    CHECK(to_card(&fallback, &card) && card.status == CARD_STATUS_INFO);
    CHECK(convert("{\"text\":\"f\",\"card\":{\"title\":\"T\",\"url\":\"javascript:x\"}}") != ERR_OK);
}

static void test_rejects(void) {
    CHECK(convert("") != ERR_OK);
    CHECK(convert("[]") != ERR_OK);
    CHECK(convert("{}") == ERR_MALFORMED_PACKET);
    CHECK(convert("{\"text\":\"\"}") == ERR_MALFORMED_PACKET);
    CHECK(convert("{\"text\":7}") == ERR_MALFORMED_PACKET);
    static char big[SLACK_MAX_PAYLOAD_BYTES + 2u];
    memset(big, 'x', sizeof(big) - 1u);
    CHECK(convert(big) == ERR_TOO_LARGE);
}

int main(void) {
    RUN_TEST(test_plain_text);
    RUN_TEST(test_attachment_becomes_card);
    RUN_TEST(test_blocks_become_card);
    RUN_TEST(test_native_card);
    RUN_TEST(test_rejects);
    return test_finish("slack_payload");
}
