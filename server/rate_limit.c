#include "rate_limit.h"

#include <stddef.h>

#define MILLI_PER_TOKEN 1000u

static uint64_t rate_capacity(const RateLimit *limit) {
    return (uint64_t)limit->burst * MILLI_PER_TOKEN;
}

void rate_bucket_init(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms) {
    bucket->milli_tokens = rate_capacity(limit);
    bucket->last_refill_ms = now_ms;
}

static void rate_bucket_refill(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms) {
    if (now_ms <= bucket->last_refill_ms) {
        return;  // Clock did not advance (or went backwards): nothing to add.
    }
    uint64_t capacity = rate_capacity(limit);
    // Clamp elapsed time to how long a full refill takes, so the product
    // below cannot overflow however long the bucket sat idle.
    uint64_t full_refill_ms = capacity / limit->per_second + 1u;
    uint64_t elapsed = (uint64_t)(now_ms - bucket->last_refill_ms);
    if (elapsed > full_refill_ms) {
        elapsed = full_refill_ms;
    }
    // per_second tokens/s == per_second milli-tokens/ms.
    uint64_t added = elapsed * limit->per_second;
    uint64_t room = capacity - bucket->milli_tokens;
    bucket->milli_tokens += (added < room) ? added : room;
    bucket->last_refill_ms = now_ms;
}

bool rate_bucket_take(TokenBucket *bucket, const RateLimit *limit, int64_t now_ms) {
    if (bucket == NULL || limit == NULL || limit->burst == 0 || limit->per_second == 0) {
        return false;
    }
    rate_bucket_refill(bucket, limit, now_ms);
    if (bucket->milli_tokens < MILLI_PER_TOKEN) {
        return false;
    }
    bucket->milli_tokens -= MILLI_PER_TOKEN;
    return true;
}
