#ifndef CLACK_UI_REMINDERS_H
#define CLACK_UI_REMINDERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

// Pure, SDL-free reminder table and natural-time parser (Part 14B).
// Used by /remind commands and "Remind me about this" actions.

#define REMINDERS_MAX_COUNT     64u
#define REMINDER_MAX_TEXT_BYTES 200u
#define REMINDER_MAX_AHEAD_MS   (366ll * 24ll * 60ll * 60ll * 1000ll)

typedef enum {
    REMINDER_PENDING   = 0,
    REMINDER_DUE       = 1,
    REMINDER_COMPLETED = 2,
} ReminderStatus;

typedef struct {
    uint64_t id;
    uint64_t channel_id;    // 0 if created standalone via /remind.
    uint64_t message_id;    // 0 if created standalone via /remind.
    int64_t fire_at_ms;     // Wall clock ms.
    int64_t created_at_ms;  // Wall clock ms.
    ReminderStatus status;
    char text[REMINDER_MAX_TEXT_BYTES + 1];
} ReminderItem;

typedef struct {
    ReminderItem items[REMINDERS_MAX_COUNT];
    uint32_t count;
} ReminderTable;

typedef struct {
    int64_t fire_at_ms;
    StrSlice text;  // Slice into original input buffer (trimmed, valid UTF-8).
} ReminderParsed;

void reminders_clear(ReminderTable *table);
bool reminders_add(ReminderTable *table, const ReminderItem *item);
bool reminders_upsert(ReminderTable *table, const ReminderItem *item);
ReminderItem *reminders_find(ReminderTable *table, uint64_t id);
const ReminderItem *reminders_find_const(const ReminderTable *table, uint64_t id);
bool reminders_snooze(ReminderTable *table, uint64_t id, int64_t new_fire_at_ms);
bool reminders_complete(ReminderTable *table, uint64_t id);
bool reminders_remove(ReminderTable *table, uint64_t id);

// Transitions any REMINDER_PENDING with fire_at_ms <= now_wall_ms to REMINDER_DUE.
// Returns the number of reminders that transitioned to DUE.
uint32_t reminders_check_due(ReminderTable *table, int64_t now_wall_ms);

// Earliest fire_at_ms among REMINDER_PENDING entries, or 0 when none are pending.
int64_t reminders_next_fire_wall_ms(const ReminderTable *table);
uint32_t reminders_count_due(const ReminderTable *table);
uint32_t reminders_count_active(const ReminderTable *table);

// Returns tomorrow at 09:00:00 local time in wall-clock milliseconds.
int64_t reminder_tomorrow_9am_ms(int64_t now_wall_ms);

// Parses a natural-time prefix at the start of `input` (after trimming leading
// whitespace):
//   * "in <N>s|m|h|d" (or sec/min/hour/day words)
//   * "tomorrow" / "tomorrow at <H[:MM][am|pm]>"
//   * "YYYY-MM-DD HH:MM"
// Sets *out_fire_at_ms and *out_rest (remaining text after the time token).
bool reminder_parse_time(StrSlice input, int64_t now_wall_ms, int64_t *out_fire_at_ms,
                         StrSlice *out_rest);

// True when trimmed input begins with "/remind" followed by end or whitespace.
bool reminder_is_command(StrSlice input);

// Parses "/remind me <time_spec> <text>" with strict UTF-8, overflow, and
// 1..REMINDER_MAX_TEXT_BYTES bounds checks.
bool reminder_parse_command(StrSlice input, int64_t now_wall_ms, ReminderParsed *out);

#endif
