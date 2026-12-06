#ifndef CLACK_SERVER_RATE_LIMIT_H
#define CLACK_SERVER_RATE_LIMIT_H

#include <stdbool.h>
#include <stdint.h>

// Token bucket rate limiter (pure integer math, no clock reads: callers pass
// a monotonic "now" so tests are deterministic).
//
// A bucket holds up to `burst` tokens and refills at `per_second` tokens per
// second. Every request costs one token; with none left it is refused.
// Tokens are tracked in thousandths so sub-second refills are exact.

typedef struct {
    uint32_t burst;       // Max tokens (>= 1).
    uint32_t per_second;  // Refill rate (>= 1).
} RateLimit;

typedef struct {
    uint64_t milli_tokens;
    int64_t last_refill_ms;
} TokenBucket;

// Starts full.
void rate_bucket_init(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms);
// Returns true and spends one token if one is available.
bool rate_bucket_take(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms);

#endif
