#include "crypto/replay_set.h"

#include <stdlib.h>

#define REPLAY_SET_MIN_CAPACITY 256u

static ReplayEntry *replay_set_slot(ReplayEntry *entries, size_t capacity, uint64_t key) {
    size_t index = (size_t)(key & (uint64_t)(capacity - 1u));
    while (entries[index].message_id != 0 && entries[index].key != key) {
        index = (index + 1u) & (capacity - 1u);
    }
    return &entries[index];
}

static ErrCode replay_set_reserve_one(ReplaySet *set) {
    if (set->count < set->capacity / 4u * 3u) {
        return ERR_OK;
    }
    if (set->capacity > SIZE_MAX / 2u / sizeof(ReplayEntry)) {
        return ERR_OUT_OF_MEMORY;
    }
    size_t capacity = (set->capacity == 0) ? REPLAY_SET_MIN_CAPACITY : set->capacity * 2u;
    ReplayEntry *entries = calloc(capacity, sizeof(*entries));
    if (entries == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    for (size_t i = 0; i < set->capacity; i++) {
        if (set->entries[i].message_id != 0) {
            *replay_set_slot(entries, capacity, set->entries[i].key) = set->entries[i];
        }
    }
    free(set->entries);
    set->entries = entries;
    set->capacity = capacity;
    return ERR_OK;
}

ErrCode replay_set_check(ReplaySet *set, uint64_t key, uint64_t message_id, ReplayVerdict *out_verdict) {
    if (set == NULL || message_id == 0 || out_verdict == NULL) {
        return ERR_INVALID_ARG;
    }
    ErrCode err = replay_set_reserve_one(set);
    if (err != ERR_OK) {
        return err;
    }
    ReplayEntry *entry = replay_set_slot(set->entries, set->capacity, key);
    if (entry->message_id != 0) {
        *out_verdict = (entry->message_id == message_id) ? REPLAY_VERDICT_REDELIVERED : REPLAY_VERDICT_REPLAYED;
        return ERR_OK;
    }
    entry->key = key;
    entry->message_id = message_id;
    set->count++;
    *out_verdict = REPLAY_VERDICT_FRESH;
    return ERR_OK;
}

void replay_set_destroy(ReplaySet *set) {
    if (set == NULL) {
        return;
    }
    free(set->entries);
    *set = (ReplaySet){0};
}
