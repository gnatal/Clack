#ifndef CLACK_UI_RECEIPTS_H
#define CLACK_UI_RECEIPTS_H

#include <stdbool.h>
#include <stdint.h>

#define RECEIPTS_MAX_ENTRIES 1024u

typedef struct {
    uint64_t channel_id;
    uint64_t user_id;
    uint64_t last_read_id;
    int64_t read_at_ms;
} ReceiptEntry;

typedef struct {
    ReceiptEntry entries[RECEIPTS_MAX_ENTRIES];
    uint32_t count;
} ReceiptTable;

void receipts_clear(ReceiptTable *table);
bool receipts_apply(ReceiptTable *table, const ReceiptEntry *entry);
void receipts_remove(ReceiptTable *table, uint64_t channel_id, uint64_t user_id);
uint32_t receipts_seen_by(const ReceiptTable *table, uint64_t channel_id, uint64_t message_id,
                          uint64_t self_user_id, uint64_t *out_user_ids, uint32_t cap);

#endif
