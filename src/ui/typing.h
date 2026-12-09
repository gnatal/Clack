#ifndef CLACK_UI_TYPING_H
#define CLACK_UI_TYPING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Typing indicators (Part 14A). Pure and SDL-free: callers pass a monotonic
// clock. The table is fixed-size (no allocation) and only ever holds peers
// the hub said are typing; entries expire on their own, or as soon as that
// person's message arrives.
//
// Idle cost: typing_next_deadline() is -1 when the table is empty, so the
// main loop keeps blocking with no timeout (0% CPU) unless someone types.

#define TYPING_MAX_ENTRIES      32u
#define TYPING_EXPIRE_MS        5000
#define TYPING_SEND_INTERVAL_MS 3000
#define TYPING_LINE_BYTES       160u

typedef struct {
    uint64_t channel_id;
    uint64_t user_id;
    int64_t expires_at_ms;
} TypingEntry;

typedef struct {
    TypingEntry entries[TYPING_MAX_ENTRIES];
    uint32_t count;
    // Our own throttle: when we last told the hub we are typing, and where.
    int64_t last_sent_ms;
    uint64_t last_sent_channel_id;
} TypingTable;

void typing_clear(TypingTable *table);
// Someone (not us) is typing: (re)starts their TYPING_EXPIRE_MS timer. When
// full, the entry closest to expiry is replaced.
void typing_on_peer(TypingTable *table, uint64_t channel_id, uint64_t user_id, int64_t now_ms);
// Their message arrived (or they left): stop showing them at once.
// True when an entry was removed.
bool typing_on_message(TypingTable *table, uint64_t channel_id, uint64_t user_id);
// Drops expired entries. True when anything changed (redraw).
bool typing_expire(TypingTable *table, int64_t now_ms);
// Earliest expiry, or -1 when nothing is shown.
int64_t typing_next_deadline(const TypingTable *table);
// Who is typing in a channel, oldest first. Returns how many were written.
uint32_t typing_users_in(const TypingTable *table, uint64_t channel_id, uint64_t *out_user_ids, uint32_t cap);
// Our keystroke in `channel_id`: true when a TYPING packet should go out now
// (at most one per TYPING_SEND_INTERVAL_MS per channel). Records the send.
bool typing_should_send(TypingTable *table, uint64_t channel_id, int64_t now_ms);
// We sent our message: the next keystroke may announce typing again at once.
void typing_on_own_send(TypingTable *table);

// "Alice is typing…", "Alice and Bob are typing…", "Alice, Bob and Carol
// are typing…", "Several people are typing…". Empty string for zero names.
// Always NUL-terminates (truncating on a UTF-8 boundary). Returns the length.
size_t typing_format_line(const char *const *names, uint32_t name_count, char *out, size_t cap);

#endif
