// Part 22: the mobile wake-up push carries IDs only, at a constant size.
#include <string.h>

#include "net/push_payload.h"
#include "test_util.h"

static PushWakeup sample(uint64_t channel_id, uint64_t message_id) {
    PushWakeup w = {0};
    for (size_t i = 0; i < PUSH_WORKSPACE_ID_BYTES; i++) {
        w.workspace_id[i] = (uint8_t)(0xa0u + i);
    }
    w.channel_id = channel_id;
    w.message_id = message_id;
    return w;
}

static void test_round_trip_both_providers(void) {
    PushProvider providers[] = {PUSH_PROVIDER_APNS, PUSH_PROVIDER_FCM};
    for (size_t p = 0; p < 2u; p++) {
        PushWakeup in = sample(42, 18446744073709551615ull);
        char body[PUSH_PAYLOAD_BYTES];
        CHECK(push_payload_build(providers[p], &in, body) == ERR_OK);
        CHECK(strlen(body) == PUSH_PAYLOAD_BYTES - 1u);
        PushWakeup out = {0};
        CHECK(push_payload_parse(body, strlen(body), &out) == ERR_OK);
        CHECK(memcmp(&in, &out, sizeof(in)) == 0);
    }
}

// The size is the same for a 1-digit and a 20-digit ID, so it leaks nothing.
static void test_constant_size(void) {
    char a[PUSH_PAYLOAD_BYTES];
    char b[PUSH_PAYLOAD_BYTES];
    PushWakeup small = sample(1, 1);
    PushWakeup big = sample(18446744073709551615ull, 18446744073709551615ull);
    CHECK(push_payload_build(PUSH_PROVIDER_APNS, &small, a) == ERR_OK);
    CHECK(push_payload_build(PUSH_PROVIDER_APNS, &big, b) == ERR_OK);
    CHECK(strlen(a) == strlen(b));
}

// Only these keys may appear: no alert body, title, sender, or preview.
static void test_no_content_fields(void) {
    char body[PUSH_PAYLOAD_BYTES];
    PushWakeup w = sample(7, 9);
    CHECK(push_payload_build(PUSH_PROVIDER_APNS, &w, body) == ERR_OK);
    CHECK(strstr(body, "\"body\"") == NULL);
    CHECK(strstr(body, "\"title\"") == NULL);
    CHECK(strstr(body, "\"loc-key\":\"CLACK_NEW_MESSAGE\"") != NULL);
    CHECK(push_payload_build(PUSH_PROVIDER_FCM, &w, body) == ERR_OK);
    CHECK(strstr(body, "notification") == NULL);  // FCM shows "notification" itself.
}

static void test_refuses_bad_input(void) {
    char body[PUSH_PAYLOAD_BYTES];
    PushWakeup zero = sample(0, 5);
    CHECK(push_payload_build(PUSH_PROVIDER_APNS, &zero, body) == ERR_INVALID_ARG);
    CHECK(push_payload_build(PUSH_PROVIDER_APNS, NULL, body) == ERR_INVALID_ARG);
    PushWakeup w = sample(3, 4);
    CHECK(push_payload_build(PUSH_PROVIDER_APNS, &w, body) == ERR_OK);
    PushWakeup out = {0};
    CHECK(push_payload_parse(body, 10, &out) == ERR_MALFORMED_PACKET);  // Wrong length.
    char *c = strstr(body, "\"c\":\"");
    CHECK(c != NULL);
    c[5] = 'x';
    CHECK(push_payload_parse(body, strlen(body), &out) == ERR_MALFORMED_PACKET);
    CHECK(out.channel_id == 0);  // Untouched on failure.
    CHECK(push_payload_build(PUSH_PROVIDER_FCM, &w, body) == ERR_OK);
    char *ws = strstr(body, "\"w\":\"");
    CHECK(ws != NULL);
    ws[5] = 'A';  // Upper-case hex is not ours.
    CHECK(push_payload_parse(body, strlen(body), &out) == ERR_MALFORMED_PACKET);
}

int main(void) {
    RUN_TEST(test_round_trip_both_providers);
    RUN_TEST(test_constant_size);
    RUN_TEST(test_no_content_fields);
    RUN_TEST(test_refuses_bad_input);
    return test_finish("push_payload");
}
