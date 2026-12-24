#include "ui/model/personal/pins.h"

#include <stddef.h>

void pins_clear(PinTable *table) {
    if (table != NULL) {
        table->count = 0;
    }
}

static int32_t pins_find(const PinTable *table, uint64_t channel_id, uint64_t message_id) {
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->entries[i].channel_id == channel_id && table->entries[i].message_id == message_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static void pins_remove_at(PinTable *table, uint32_t index) {
    table->entries[index] = table->entries[table->count - 1u];
    table->count--;
}

bool pins_apply(PinTable *table, const PinEntry *pin, bool is_pinned) {
    if (table == NULL || pin == NULL || pin->channel_id == 0 || pin->message_id == 0) {
        return false;
    }
    int32_t found = pins_find(table, pin->channel_id, pin->message_id);
    if (!is_pinned) {
        if (found < 0) {
            return false;
        }
        pins_remove_at(table, (uint32_t)found);
        return true;
    }
    if (found >= 0) {
        table->entries[found] = *pin;
        return true;
    }
    if (table->count >= PINS_MAX_TOTAL ||
        pins_count_in(table, pin->channel_id) >= PINS_MAX_PER_CHANNEL) {
        return false;
    }
    table->entries[table->count++] = *pin;
    return true;
}

bool pins_contains(const PinTable *table, uint64_t channel_id, uint64_t message_id) {
    return table != NULL && pins_find(table, channel_id, message_id) >= 0;
}

uint32_t pins_count_in(const PinTable *table, uint64_t channel_id) {
    if (table == NULL) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->entries[i].channel_id == channel_id) {
            n++;
        }
    }
    return n;
}
