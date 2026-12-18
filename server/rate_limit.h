#ifndef CLACK_SERVER_RATE_LIMIT_H
#define CLACK_SERVER_RATE_LIMIT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t burst;
    uint32_t per_second;
} RateLimit;

typedef struct {
    uint64_t milli_tokens;
    int64_t last_refill_ms;
} TokenBucket;

void rate_bucket_init(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms);
bool rate_bucket_take(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms);

#endif
