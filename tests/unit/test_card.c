#include <stdio.h>
#include <string.h>

#include "core/card.h"
#include "test_util.h"

static const char DEPLOY[] =
    "{\"status\":\"success\",\"title\":\"Deploy #42\",\"url\":\"https://ci.example.com/42\",\"text\":\"All \\\"green\\\"\","
    "\"fields\":[{\"name\":\"Branch\",\"value\":\"main\"}],"
    "\"actions\":[{\"type\":\"button\",\"id\":\"rollback\",\"label\":\"Roll back\",\"value\":\"42\"},"
    "{\"type\":\"select\",\"id\":\"env\",\"label\":\"Environment\",\"options\":["
    "{\"label\":\"Staging\",\"value\":\"stg\"},{\"label\":\"Production\",\"value\":\"prd\"}]},"
    "{\"type\":\"link\",\"label\":\"Logs\",\"url\":\"https://ci.example.com/42/logs\"}]}";

static ErrCode parse(const char *json, Card *card) {
    return card_parse(str_from_cstr(json), card);
}

static void test_parse_and_round_trip(void) {
    Card card;
    CHECK(parse(DEPLOY, &card) == ERR_OK);
    CHECK(card.status == CARD_STATUS_SUCCESS && card.field_count == 1 && card.action_count == 3);
    CHECK(strcmp(card.text, "All \"green\"") == 0);
    char body[8193];
    size_t len = 0;
    CHECK(card_make_body(str_from_cstr("Deploy ok"), &card, body, sizeof(body), &len) == ERR_OK);
    StrSlice fallback = {0};
    StrSlice json = {0};
    CHECK(card_split_body(str_make(body, len), &fallback, &json));
    CHECK(str_equals(fallback, str_from_cstr("Deploy ok")));
    Card again;
    CHECK(card_parse(json, &again) == ERR_OK);
    CHECK(memcmp(&card, &again, sizeof(card)) == 0);
}

static void test_resolve_action(void) {
    Card card;
    StrSlice id = {0};
    StrSlice value = {0};
    CHECK(parse(DEPLOY, &card) == ERR_OK);
    CHECK(card_resolve_action(&card, 0, 0, &id, &value) && str_equals(id, str_from_cstr("rollback")) &&
          str_equals(value, str_from_cstr("42")));
    CHECK(card_resolve_action(&card, 1, 1, &id, &value) && str_equals(value, str_from_cstr("prd")));
    CHECK(!card_resolve_action(&card, 1, 2, &id, &value));
    CHECK(!card_resolve_action(&card, 2, 0, &id, &value));
    CHECK(!card_resolve_action(&card, 3, 0, &id, &value));
}

static void test_rejects_bad_cards(void) {
    static const char *const BAD[] = {
        "", "[]", "{}", "{\"title\":5}", "{\"title\":\"a\\nb\"}", "{\"title\":\"x\",\"status\":\"pink\"}",
        "{\"title\":\"x\",\"url\":\"javascript:alert(1)\"}", "{\"title\":\"x\",\"url\":\"file:///etc/passwd\"}",
        "{\"title\":\"x\",\"actions\":[{\"type\":\"button\",\"id\":\"a b\",\"label\":\"L\"}]}",
        "{\"title\":\"x\",\"actions\":[{\"type\":\"button\",\"id\":\"a\"}]}",
        "{\"title\":\"x\",\"actions\":[{\"type\":\"select\",\"id\":\"a\",\"label\":\"L\",\"options\":[]}]}",
        "{\"title\":\"x\",\"actions\":[{\"type\":\"link\",\"label\":\"L\",\"url\":\"data:text/html,x\"}]}",
        "{\"title\":\"x\",\"fields\":[{\"value\":\"no name\"}]}",
    };
    Card card;
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        CHECK(parse(BAD[i], &card) != ERR_OK);
    }
}

static void test_caps(void) {
    char json[4096];
    size_t n = (size_t)snprintf(json, sizeof(json), "{\"title\":\"x\",\"actions\":[");
    for (int i = 0; i < 6; i++) {
        n += (size_t)snprintf(json + n, sizeof(json) - n, "%s{\"type\":\"button\",\"id\":\"a%d\",\"label\":\"L\"}",
                              (i > 0) ? "," : "", i);
    }
    snprintf(json + n, sizeof(json) - n, "]}");
    Card card;
    CHECK(parse(json, &card) != ERR_OK);
    char deep[1024] = "{\"title\":\"x\",\"text\":";
    for (int i = 0; i < 200; i++) {
        strncat(deep, "[", sizeof(deep) - strlen(deep) - 1u);
    }
    CHECK(parse(deep, &card) != ERR_OK);
    static char big[CARD_MAX_JSON_BYTES + 64u];
    memset(big, ' ', sizeof(big) - 1u);
    big[0] = '{';
    CHECK(parse(big, &card) == ERR_TOO_LARGE);
}

static void test_normalize(void) {
    char body[8193];
    char out[8193];
    size_t len = 0;
    CHECK(card_normalize_body(str_from_cstr("plain"), out, sizeof(out), &len) == ERR_NOT_FOUND);
    snprintf(body, sizeof(body), "hi%s{ \"title\" : \"T\", \"unknown\": 1 }", CARD_MARKER);
    CHECK(card_normalize_body(str_from_cstr(body), out, sizeof(out), &len) == ERR_OK);
    CHECK(len > 0 && strstr(out, "unknown") == NULL && strstr(out, "\"T\"") != NULL);
    snprintf(body, sizeof(body), "hi%s{broken", CARD_MARKER);
    CHECK(card_normalize_body(str_from_cstr(body), out, sizeof(out), &len) != ERR_OK);
}

int main(void) {
    RUN_TEST(test_parse_and_round_trip);
    RUN_TEST(test_resolve_action);
    RUN_TEST(test_rejects_bad_cards);
    RUN_TEST(test_caps);
    RUN_TEST(test_normalize);
    return test_finish("card");
}
