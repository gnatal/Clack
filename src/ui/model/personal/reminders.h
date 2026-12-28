#ifndef CLACK_UI_REMINDERS_H
#define CLACK_UI_REMINDERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define REMINDERS_MAX_COUNT     64u
#define REMINDER_MAX_TEXT_BYTES 200u
#define REMINDER_MAX_AHEAD_MS   (366ll * 24ll * 60ll * 60ll * 1000ll)

typedef enum {
    REMINDER_PENDING   = 0,
    REMINDER_DUE       = 1,
    REMINDER_COMPLETED = 2,
    REMINDER_ARCHIVED  = 3,
} ReminderStatus;

typedef struct {
    uint64_t id;
    uint64_t channel_id;
    uint64_t message_id;
    int64_t fire_at_ms;
    int64_t created_at_ms;
    ReminderStatus status;
    char text[REMINDER_MAX_TEXT_BYTES + 1];
} ReminderItem;

typedef struct {
    ReminderItem items[REMINDERS_MAX_COUNT];
    uint32_t count;
} ReminderTable;

typedef struct {
    int64_t fire_at_ms;
    StrSlice text;
} ReminderParsed;

bool reminder_status_is_valid(uint8_t raw);
bool reminder_is_active(ReminderStatus status);

bool reminders_add(ReminderTable *table, const ReminderItem *item);
bool reminders_upsert(ReminderTable *table, const ReminderItem *item);
ReminderItem *reminders_find(ReminderTable *table, uint64_t id);
const ReminderItem *reminders_find_const(const ReminderTable *table, uint64_t id);
bool reminders_snooze(ReminderTable *table, uint64_t id, int64_t new_fire_at_ms);
bool reminders_complete(ReminderTable *table, uint64_t id);
bool reminders_archive(ReminderTable *table, uint64_t id);
bool reminders_restore(ReminderTable *table, uint64_t id);
bool reminders_remove(ReminderTable *table, uint64_t id);

uint32_t reminders_check_due(ReminderTable *table, int64_t now_wall_ms);

int64_t reminders_next_fire_wall_ms(const ReminderTable *table);
uint32_t reminders_count_active(const ReminderTable *table);
uint32_t reminders_count_by_status(const ReminderTable *table, ReminderStatus status);
uint64_t reminders_evictable_id(const ReminderTable *table);

int64_t reminder_tomorrow_9am_ms(int64_t now_wall_ms);

bool reminder_parse_time(StrSlice input, int64_t now_wall_ms, int64_t *out_fire_at_ms,
                         StrSlice *out_rest);

bool reminder_is_command(StrSlice input);

bool reminder_parse_command(StrSlice input, int64_t now_wall_ms, ReminderParsed *out);

#endif
