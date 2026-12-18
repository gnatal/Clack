#ifndef CLACK_UI_TYPING_H
#define CLACK_UI_TYPING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
    int64_t last_sent_ms;
    uint64_t last_sent_channel_id;
} TypingTable;

void typing_clear(TypingTable *table);
void typing_on_peer(TypingTable *table, uint64_t channel_id, uint64_t user_id, int64_t now_ms);
bool typing_on_message(TypingTable *table, uint64_t channel_id, uint64_t user_id);
bool typing_expire(TypingTable *table, int64_t now_ms);
int64_t typing_next_deadline(const TypingTable *table);
uint32_t typing_users_in(const TypingTable *table, uint64_t channel_id, uint64_t *out_user_ids, uint32_t cap);
bool typing_should_send(TypingTable *table, uint64_t channel_id, int64_t now_ms);
void typing_on_own_send(TypingTable *table);

size_t typing_format_line(const char *const *names, uint32_t name_count, char *out, size_t cap);

#endif
