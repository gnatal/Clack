#ifndef CLACK_CRYPTO_REPLAY_SET_H
#define CLACK_CRYPTO_REPLAY_SET_H

#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct {
    uint64_t key;
    uint64_t message_id;
} ReplayEntry;

typedef struct {
    ReplayEntry *entries;
    size_t capacity;
    size_t count;
} ReplaySet;

typedef enum {
    REPLAY_VERDICT_FRESH,
    REPLAY_VERDICT_REDELIVERED,
    REPLAY_VERDICT_REPLAYED,
} ReplayVerdict;

ErrCode replay_set_check(ReplaySet *set, uint64_t key, uint64_t message_id, ReplayVerdict *out_verdict);
void replay_set_destroy(ReplaySet *set);

#endif
