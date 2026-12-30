#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "fake_idp.h"
#include "net/sso_callback.h"
#include "net/sso_flow.h"
#include "test_util.h"

static atomic_uint g_wakes;

static void on_wake(void *ctx) {
    (void)ctx;
    atomic_fetch_add(&g_wakes, 1u);
}

static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static bool wait_result(SsoFlow *flow, SsoFlowResult *out) {
    for (uint32_t i = 0; i < 1000u; i++) {
        if (sso_flow_poll(flow, out)) {
            return true;
        }
        sleep_ms(5);
    }
    return false;
}

static SsoFlowConfig config_for(const FakeIdp *idp) {
    SsoFlowConfig c = {.client_id = "clack desktop&co"};
    snprintf(c.authorize_url, sizeof(c.authorize_url), "https://idp.example.com/authorize?tenant=a");
    snprintf(c.token_url, sizeof(c.token_url), "http://127.0.0.1:%u/token", (unsigned)idp->port);
    return c;
}

static SsoFlow *start_flow(FakeIdp *idp, uint32_t timeout_ms) {
    SsoFlowConfig config = config_for(idp);
    config.browser_timeout_ms = timeout_ms;
    SsoFlow *flow = NULL;
    CHECK(sso_flow_start(&config, on_wake, NULL, &flow) == ERR_OK);
    if (flow == NULL) {
        exit(1);
    }
    const char *url = sso_flow_browser_url(flow);
    CHECK(strncmp(url, "https://idp.example.com/authorize?tenant=a&response_type=code&", 62) == 0);
    idp_read_browser_url(idp, url);
    CHECK(strcmp(idp->client_id, "clack desktop&co") == 0);
    return flow;
}

static void reply_good(FakeIdp *idp, char *out, size_t cap) {
    (void)idp;
    snprintf(out, cap, "{\"access_token\":\"x\",\"token_type\":\"Bearer\",\"id_token\":\"aaa.bbb.ccc\"}");
}

static void reply_without_token(FakeIdp *idp, char *out, size_t cap) {
    (void)idp;
    snprintf(out, cap, "{\"access_token\":\"x\"}");
}

static void reply_long_token(FakeIdp *idp, char *out, size_t cap) {
    (void)idp;
    snprintf(out, cap, "{\"id_token\":\"%05000d\"}", 1);
}

static void reply_huge(FakeIdp *idp, char *out, size_t cap) {
    (void)idp;
    snprintf(out, cap, "{\"id_token\":\"%070000d\"}", 1);
}

static void test_good_flow(void) {
    FakeIdp idp;
    idp_start(&idp, reply_good, NULL);
    atomic_store(&g_wakes, 0u);
    SsoFlow *flow = start_flow(&idp, 0);
    SsoFlowResult result = {0};
    CHECK(!sso_flow_poll(flow, &result));
    CHECK(idp_browser_visit(&idp, "code=stolen&state=wrong") == ERR_IO);
    CHECK(idp_browser_visit(&idp, "code=stolen") == ERR_IO);
    CHECK(!sso_flow_poll(flow, &result));
    CHECK(idp_browser_approve(&idp) == ERR_OK);
    CHECK(wait_result(flow, &result));
    CHECK(result.status == ERR_OK);
    CHECK(strcmp(result.id_token, "aaa.bbb.ccc") == 0 && result.id_token_len == 11u);
    CHECK(strcmp(result.nonce, idp.nonce) == 0);
    CHECK(atomic_load(&g_wakes) == 1u);
    CHECK(atomic_load(&idp.token_requests) == 1u);
    sso_flow_stop(&flow);
    CHECK(flow == NULL);
    idp_stop(&idp);
}

static void check_bad_reply(FakeIdpReplyFn reply, int status, ErrCode expected) {
    FakeIdp idp;
    idp_start(&idp, reply, NULL);
    idp.status = status;
    SsoFlow *flow = start_flow(&idp, 0);
    SsoFlowResult result = {0};
    CHECK(idp_browser_approve(&idp) == ERR_OK);
    CHECK(wait_result(flow, &result));
    CHECK(result.status == expected);
    sso_flow_stop(&flow);
    idp_stop(&idp);
}

static void test_bad_replies(void) {
    check_bad_reply(reply_without_token, 200, ERR_NOT_FOUND);
    check_bad_reply(reply_long_token, 200, ERR_TOO_LARGE);
    check_bad_reply(reply_huge, 200, ERR_TOO_LARGE);
    check_bad_reply(reply_good, 400, ERR_IO);
    check_bad_reply(reply_good, 302, ERR_IO);
}

static void test_refused_timeout_and_cancel(void) {
    FakeIdp idp;
    idp_start(&idp, reply_good, NULL);
    SsoFlowResult result = {0};
    SsoFlow *flow = start_flow(&idp, 0);
    char query[IDP_VALUE_BYTES * 2u];
    snprintf(query, sizeof(query), "error=access_denied&state=%s", idp.state);
    CHECK(idp_browser_visit(&idp, query) == ERR_OK);
    CHECK(wait_result(flow, &result) && result.status == ERR_FORBIDDEN);
    sso_flow_stop(&flow);

    flow = start_flow(&idp, 50u);
    CHECK(wait_result(flow, &result) && result.status == ERR_TIMEOUT);
    sso_flow_stop(&flow);

    atomic_store(&g_wakes, 0u);
    flow = start_flow(&idp, 0);
    sso_flow_stop(&flow);
    sleep_ms(100);
    CHECK(atomic_load(&g_wakes) == 0u);
    CHECK(idp_browser_approve(&idp) != ERR_OK);
    CHECK(atomic_load(&idp.token_requests) == 0u);
    idp_stop(&idp);
}

static void test_unsafe_urls(void) {
    static const char *const BAD[] = {"http://idp.example.com/a", "http://127.0.0.1.evil.com/a", "file:///etc/passwd",
                                      "https://idp.example.com/a#x", "https://user@idp.example.com/a", ""};
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        SsoFlow *flow = NULL;
        SsoFlowConfig good = {.authorize_url = "https://a.example/x", .token_url = "https://a.example/t",
                              .client_id = "c"};
        SsoFlowConfig c = good;
        snprintf(c.authorize_url, sizeof(c.authorize_url), "%s", BAD[i]);
        CHECK(sso_flow_start(&c, NULL, NULL, &flow) == ERR_INVALID_ARG && flow == NULL);
        c = good;
        snprintf(c.token_url, sizeof(c.token_url), "%s", BAD[i]);
        CHECK(sso_flow_start(&c, NULL, NULL, &flow) == ERR_INVALID_ARG && flow == NULL);
    }
}

static SsoCallbackKind parse(const char *request, char out_code[SSO_MAX_CODE_BYTES + 1]) {
    return sso_callback_parse(str_from_cstr(request), "st", out_code);
}

static void test_callback_parser(void) {
    char code[SSO_MAX_CODE_BYTES + 1] = {0};
    CHECK(parse("GET /callback?code=a%2Fb&state=st HTTP/1.1\r\n", code) == SSO_CALLBACK_CODE);
    CHECK(strcmp(code, "a/b") == 0);
    CHECK(parse("GET /callback?state=st&code=a%41 HTTP/1.1\r\n", code) == SSO_CALLBACK_CODE);
    CHECK(strcmp(code, "aA") == 0);
    CHECK(parse("POST /callback?code=a&state=st HTTP/1.1\r\n", code) == SSO_CALLBACK_OTHER);
    CHECK(parse("GET /favicon.ico HTTP/1.1\r\n", code) == SSO_CALLBACK_OTHER);
    CHECK(parse("GET /callback?code=a&state=st", code) == SSO_CALLBACK_OTHER);
    CHECK(parse("GET /callback?code=a&state=s HTTP/1.1\r\n", code) == SSO_CALLBACK_OTHER);
    CHECK(parse("GET /callback?code=a&state=st&state=st HTTP/1.1\r\n", code) == SSO_CALLBACK_OTHER);
    CHECK(parse("GET /callback?code=a&code=b&state=st HTTP/1.1\r\n", code) == SSO_CALLBACK_REFUSED);
    CHECK(parse("GET /callback?code=a%0d%0ab&state=st HTTP/1.1\r\n", code) == SSO_CALLBACK_REFUSED);
    CHECK(parse("GET /callback?code=a%4&state=st HTTP/1.1\r\n", code) == SSO_CALLBACK_REFUSED);
    CHECK(parse("GET /callback?error=access_denied&state=st HTTP/1.1\r\n", code) == SSO_CALLBACK_REFUSED);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    CHECK(plat_net_init() == ERR_OK);
    test_callback_parser();
    test_unsafe_urls();
    test_good_flow();
    test_bad_replies();
    test_refused_timeout_and_cancel();
    return test_finish("sso_flow");
}
