#include "ui/model/personal/receipts.h"

#include <stddef.h>

void receipts_clear(ReceiptTable *table) {
    if (table != NULL) {
        table->count = 0;
    }
}

static int32_t receipts_find(const ReceiptTable *table, uint64_t channel_id, uint64_t user_id) {
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->entries[i].channel_id == channel_id && table->entries[i].user_id == user_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

bool receipts_apply(ReceiptTable *table, const ReceiptEntry *entry) {
    if (table == NULL || entry == NULL || entry->channel_id == 0 || entry->user_id == 0) {
        return false;
    }
    int32_t found = receipts_find(table, entry->channel_id, entry->user_id);
    if (found >= 0) {
        table->entries[found] = *entry;
        return true;
    }
    if (table->count >= RECEIPTS_MAX_ENTRIES) {
        return false;
    }
    table->entries[table->count++] = *entry;
    return true;
}

void receipts_remove(ReceiptTable *table, uint64_t channel_id, uint64_t user_id) {
    if (table == NULL) {
        return;
    }
    int32_t found = receipts_find(table, channel_id, user_id);
    if (found >= 0) {
        table->entries[found] = table->entries[table->count - 1u];
        table->count--;
    }
}

uint32_t receipts_seen_by(const ReceiptTable *table, uint64_t channel_id, uint64_t message_id,
                          uint64_t self_user_id, uint64_t *out_user_ids, uint32_t cap) {
    if (table == NULL || out_user_ids == NULL || message_id == 0) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < table->count && n < cap; i++) {
        const ReceiptEntry *e = &table->entries[i];
        if (e->channel_id == channel_id && e->user_id != self_user_id && e->last_read_id >= message_id) {
            out_user_ids[n++] = e->user_id;
        }
    }
    return n;
}
