#ifndef CLACK_UI_PINS_H
#define CLACK_UI_PINS_H

#include <stdbool.h>
#include <stdint.h>

#define PINS_MAX_PER_CHANNEL 100u
#define PINS_MAX_TOTAL       2048u

typedef struct {
    uint64_t channel_id;
    uint64_t message_id;
    uint64_t pinned_by;
    int64_t pinned_at_ms;
} PinEntry;

typedef struct {
    PinEntry entries[PINS_MAX_TOTAL];
    uint32_t count;
} PinTable;

void pins_clear(PinTable *table);
bool pins_apply(PinTable *table, const PinEntry *pin, bool is_pinned);
bool pins_contains(const PinTable *table, uint64_t channel_id, uint64_t message_id);
uint32_t pins_count_in(const PinTable *table, uint64_t channel_id);
uint32_t pins_list(const PinTable *table, uint64_t channel_id, PinEntry *out, uint32_t cap);
void pins_clear_channel(PinTable *table, uint64_t channel_id);

#endif
