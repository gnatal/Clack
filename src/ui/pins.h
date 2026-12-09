#ifndef CLACK_UI_PINS_H
#define CLACK_UI_PINS_H

#include <stdbool.h>
#include <stdint.h>

// Pinned messages known to this client (Part 14A). Pure and SDL-free.
// Mirrors the hub: rebuilt from PIN_UPDATE packets on every bootstrap and
// kept current by live ones. Fixed-size: the hub caps pins per channel at
// PINS_MAX_PER_CHANNEL, and the table as a whole at PINS_MAX_TOTAL (extra
// pins beyond that are not shown until others are removed).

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
// Adds/updates (is_pinned) or removes a pin. True when the table changed.
bool pins_apply(PinTable *table, const PinEntry *pin, bool is_pinned);
bool pins_contains(const PinTable *table, uint64_t channel_id, uint64_t message_id);
uint32_t pins_count_in(const PinTable *table, uint64_t channel_id);
// The channel's pins, most recently pinned first. Returns how many were written.
uint32_t pins_list(const PinTable *table, uint64_t channel_id, PinEntry *out, uint32_t cap);
// Forget a channel we left.
void pins_clear_channel(PinTable *table, uint64_t channel_id);

#endif
