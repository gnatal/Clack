#include "rate_limit.h"
#include "test_util.h"

static void test_burst_then_refuse(void) {
    RateLimit limit = {.burst = 3, .per_second = 1};
    TokenBucket bucket = {0};
    rate_bucket_init(&bucket, &limit, 1000);
    CHECK(rate_bucket_take(&bucket, &limit, 1000));
    CHECK(rate_bucket_take(&bucket, &limit, 1000));
    CHECK(rate_bucket_take(&bucket, &limit, 1000));
    CHECK(!rate_bucket_take(&bucket, &limit, 1000));  // Burst spent.
}

static void test_refills_over_time(void) {
    RateLimit limit = {.burst = 2, .per_second = 4};  // One token per 250 ms.
    TokenBucket bucket = {0};
    rate_bucket_init(&bucket, &limit, 0);
    CHECK(rate_bucket_take(&bucket, &limit, 0));
    CHECK(rate_bucket_take(&bucket, &limit, 0));
    CHECK(!rate_bucket_take(&bucket, &limit, 249));
    CHECK(rate_bucket_take(&bucket, &limit, 250));
    CHECK(!rate_bucket_take(&bucket, &limit, 250));
}

static void test_never_exceeds_burst_after_idle(void) {
    RateLimit limit = {.burst = 2, .per_second = 1000000};
    TokenBucket bucket = {0};
    rate_bucket_init(&bucket, &limit, 0);
    CHECK(rate_bucket_take(&bucket, &limit, 0));
    // Years of idle time must neither overflow nor bank more than `burst`.
    int64_t later = (int64_t)1 << 50;
    CHECK(rate_bucket_take(&bucket, &limit, later));
    CHECK(rate_bucket_take(&bucket, &limit, later));
    CHECK(!rate_bucket_take(&bucket, &limit, later));
}

static void test_clock_going_backwards_is_harmless(void) {
    RateLimit limit = {.burst = 1, .per_second = 1};
    TokenBucket bucket = {0};
    rate_bucket_init(&bucket, &limit, 5000);
    CHECK(rate_bucket_take(&bucket, &limit, 5000));
    CHECK(!rate_bucket_take(&bucket, &limit, 1000));
    CHECK(rate_bucket_take(&bucket, &limit, 6000));
}

static void test_invalid_limits_refuse(void) {
    RateLimit zero = {.burst = 0, .per_second = 1};
    TokenBucket bucket = {0};
    CHECK(!rate_bucket_take(&bucket, &zero, 0));
    CHECK(!rate_bucket_take(NULL, &zero, 0));
}

int main(void) {
    RUN_TEST(test_burst_then_refuse);
    RUN_TEST(test_refills_over_time);
    RUN_TEST(test_never_exceeds_burst_after_idle);
    RUN_TEST(test_clock_going_backwards_is_harmless);
    RUN_TEST(test_invalid_limits_refuse);
    return test_finish("rate_limit");
}
