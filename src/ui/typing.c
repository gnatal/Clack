#include "ui/typing.h"

#include <stdio.h>
#include <string.h>

void typing_clear(TypingTable *table) {
    if (table != NULL) {
        TypingTable empty = {0};
        *table = empty;
    }
}

static int32_t typing_find(const TypingTable *table, uint64_t channel_id, uint64_t user_id) {
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->entries[i].channel_id == channel_id && table->entries[i].user_id == user_id) {
            return (int32_t)i;
        }
    }
    return -1;
}

static void typing_remove_at(TypingTable *table, uint32_t index) {
    // Keep arrival order (the line lists people oldest first).
    for (uint32_t i = index + 1u; i < table->count; i++) {
        table->entries[i - 1u] = table->entries[i];
    }
    table->count--;
}

void typing_on_peer(TypingTable *table, uint64_t channel_id, uint64_t user_id, int64_t now_ms) {
    if (table == NULL || channel_id == 0 || user_id == 0) {
        return;
    }
    int32_t found = typing_find(table, channel_id, user_id);
    if (found >= 0) {
        table->entries[found].expires_at_ms = now_ms + TYPING_EXPIRE_MS;
        return;
    }
    if (table->count >= TYPING_MAX_ENTRIES) {
        uint32_t oldest = 0;
        for (uint32_t i = 1; i < table->count; i++) {
            if (table->entries[i].expires_at_ms < table->entries[oldest].expires_at_ms) {
                oldest = i;
            }
        }
        typing_remove_at(table, oldest);
    }
    TypingEntry entry = {.channel_id = channel_id, .user_id = user_id, .expires_at_ms = now_ms + TYPING_EXPIRE_MS};
    table->entries[table->count++] = entry;
}

bool typing_on_message(TypingTable *table, uint64_t channel_id, uint64_t user_id) {
    if (table == NULL) {
        return false;
    }
    int32_t found = typing_find(table, channel_id, user_id);
    if (found < 0) {
        return false;
    }
    typing_remove_at(table, (uint32_t)found);
    return true;
}

bool typing_expire(TypingTable *table, int64_t now_ms) {
    if (table == NULL) {
        return false;
    }
    bool has_changed = false;
    uint32_t i = 0;
    while (i < table->count) {
        if (table->entries[i].expires_at_ms <= now_ms) {
            typing_remove_at(table, i);
            has_changed = true;
        } else {
            i++;
        }
    }
    return has_changed;
}

int64_t typing_next_deadline(const TypingTable *table) {
    if (table == NULL || table->count == 0) {
        return -1;
    }
    int64_t earliest = table->entries[0].expires_at_ms;
    for (uint32_t i = 1; i < table->count; i++) {
        if (table->entries[i].expires_at_ms < earliest) {
            earliest = table->entries[i].expires_at_ms;
        }
    }
    return earliest;
}

uint32_t typing_users_in(const TypingTable *table, uint64_t channel_id, uint64_t *out_user_ids, uint32_t cap) {
    if (table == NULL || out_user_ids == NULL) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < table->count && n < cap; i++) {
        if (table->entries[i].channel_id == channel_id) {
            out_user_ids[n++] = table->entries[i].user_id;
        }
    }
    return n;
}

bool typing_should_send(TypingTable *table, uint64_t channel_id, int64_t now_ms) {
    if (table == NULL || channel_id == 0) {
        return false;
    }
    bool is_same_channel = table->last_sent_channel_id == channel_id;
    if (is_same_channel && table->last_sent_ms != 0 && now_ms - table->last_sent_ms < TYPING_SEND_INTERVAL_MS) {
        return false;
    }
    table->last_sent_ms = now_ms;
    table->last_sent_channel_id = channel_id;
    return true;
}

void typing_on_own_send(TypingTable *table) {
    if (table != NULL) {
        table->last_sent_ms = 0;
        table->last_sent_channel_id = 0;
    }
}

static size_t typing_utf8_seq_len(unsigned char lead) {
    if (lead < 0x80u) {
        return 1u;
    }
    if (lead >= 0xF0u) {
        return 4u;
    }
    return (lead >= 0xE0u) ? 3u : 2u;
}

// Length of `text[0..len)` without a trailing incomplete UTF-8 sequence.
static size_t typing_utf8_floor(const char *text, size_t len) {
    size_t lead = len;
    while (lead > 0 && len - lead < 4u) {
        lead--;
        unsigned char c = (unsigned char)text[lead];
        if ((c & 0xC0u) != 0x80u) {
            size_t need = typing_utf8_seq_len(c);
            return (lead + need <= len) ? len : lead;
        }
    }
    return lead;
}

size_t typing_format_line(const char *const *names, uint32_t name_count, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (names == NULL || name_count == 0) {
        return 0;
    }
    int n = 0;
    if (name_count == 1) {
        n = snprintf(out, cap, "%s is typing…", names[0]);
    } else if (name_count == 2) {
        n = snprintf(out, cap, "%s and %s are typing…", names[0], names[1]);
    } else if (name_count == 3) {
        n = snprintf(out, cap, "%s, %s and %s are typing…", names[0], names[1], names[2]);
    } else {
        n = snprintf(out, cap, "Several people are typing…");
    }
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    size_t len = (size_t)n;
    if (len >= cap) {
        len = typing_utf8_floor(out, cap - 1u);
        out[len] = '\0';
    }
    return len;
}
