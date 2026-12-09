#ifndef CLACK_UI_RECEIPTS_H
#define CLACK_UI_RECEIPTS_H

#include <stdbool.h>
#include <stdint.h>

// Opt-in read receipts (Part 14A). Pure and SDL-free. Holds the read
// cursors other members chose to share (the hub only relays shared ones).
// Nothing is shown, and our own cursor is never shared, unless the
// "Send & show read receipts" preference is on.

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
// Stores (or replaces) a member's cursor. True when the table changed.
bool receipts_apply(ReceiptTable *table, const ReceiptEntry *entry);
// Forget one member's cursor (they left the channel).
void receipts_remove(ReceiptTable *table, uint64_t channel_id, uint64_t user_id);
// Users other than `self_user_id` whose cursor has reached `message_id` in
// the channel, in table order. Returns how many were written.
uint32_t receipts_seen_by(const ReceiptTable *table, uint64_t channel_id, uint64_t message_id,
                          uint64_t self_user_id, uint64_t *out_user_ids, uint32_t cap);

#endif
