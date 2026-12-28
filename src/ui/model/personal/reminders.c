#include "ui/model/personal/reminders.h"

#include <string.h>
#include <time.h>

bool reminder_status_is_valid(uint8_t raw) {
    return raw <= (uint8_t)REMINDER_ARCHIVED;
}

bool reminder_is_active(ReminderStatus status) {
    return status == REMINDER_PENDING || status == REMINDER_DUE;
}

static bool reminder_item_is_valid(const ReminderItem *item) {
    if (item == NULL || item->id == 0 || item->fire_at_ms <= 0 || item->created_at_ms < 0 ||
        !reminder_status_is_valid((uint8_t)item->status)) {
        return false;
    }
    size_t len = strnlen(item->text, sizeof(item->text));
    if (len == 0 || len > REMINDER_MAX_TEXT_BYTES) {
        return false;
    }
    StrSlice s = str_make(item->text, len);
    return utf8_is_valid(s.ptr, s.len) && !str_has_control_chars(s, false);
}

ReminderItem *reminders_find(ReminderTable *table, uint64_t id) {
    if (table == NULL || id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].id == id) {
            return &table->items[i];
        }
    }
    return NULL;
}

const ReminderItem *reminders_find_const(const ReminderTable *table, uint64_t id) {
    if (table == NULL || id == 0) {
        return NULL;
    }
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].id == id) {
            return &table->items[i];
        }
    }
    return NULL;
}

bool reminders_add(ReminderTable *table, const ReminderItem *item) {
    if (table == NULL || !reminder_item_is_valid(item) ||
        reminders_find_const(table, item->id) != NULL || table->count >= REMINDERS_MAX_COUNT) {
        return false;
    }
    table->items[table->count++] = *item;
    return true;
}

bool reminders_upsert(ReminderTable *table, const ReminderItem *item) {
    if (table == NULL || !reminder_item_is_valid(item)) {
        return false;
    }
    ReminderItem *existing = reminders_find(table, item->id);
    if (existing != NULL) {
        *existing = *item;
        return true;
    }
    if (table->count >= REMINDERS_MAX_COUNT) {
        return false;
    }
    table->items[table->count++] = *item;
    return true;
}

bool reminders_snooze(ReminderTable *table, uint64_t id, int64_t new_fire_at_ms) {
    ReminderItem *item = reminders_find(table, id);
    if (item == NULL || new_fire_at_ms <= 0) {
        return false;
    }
    item->fire_at_ms = new_fire_at_ms;
    item->status = REMINDER_PENDING;
    return true;
}

bool reminders_complete(ReminderTable *table, uint64_t id) {
    ReminderItem *item = reminders_find(table, id);
    if (item == NULL) {
        return false;
    }
    item->status = REMINDER_COMPLETED;
    return true;
}

bool reminders_archive(ReminderTable *table, uint64_t id) {
    ReminderItem *item = reminders_find(table, id);
    if (item == NULL) {
        return false;
    }
    item->status = REMINDER_ARCHIVED;
    return true;
}

bool reminders_restore(ReminderTable *table, uint64_t id) {
    ReminderItem *item = reminders_find(table, id);
    if (item == NULL || item->status != REMINDER_ARCHIVED) {
        return false;
    }
    item->status = REMINDER_PENDING;
    return true;
}

bool reminders_remove(ReminderTable *table, uint64_t id) {
    if (table == NULL || id == 0) {
        return false;
    }
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].id == id) {
            for (uint32_t j = i; j + 1u < table->count; j++) {
                table->items[j] = table->items[j + 1u];
            }
            table->count--;
            memset(&table->items[table->count], 0, sizeof(table->items[table->count]));
            return true;
        }
    }
    return false;
}

uint32_t reminders_check_due(ReminderTable *table, int64_t now_wall_ms) {
    if (table == NULL || now_wall_ms <= 0) {
        return 0;
    }
    uint32_t triggered = 0;
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].status == REMINDER_PENDING && table->items[i].fire_at_ms <= now_wall_ms) {
            table->items[i].status = REMINDER_DUE;
            triggered++;
        }
    }
    return triggered;
}

int64_t reminders_next_fire_wall_ms(const ReminderTable *table) {
    if (table == NULL) {
        return 0;
    }
    int64_t soonest = 0;
    for (uint32_t i = 0; i < table->count; i++) {
        if (table->items[i].status == REMINDER_PENDING && table->items[i].fire_at_ms > 0) {
            if (soonest == 0 || table->items[i].fire_at_ms < soonest) {
                soonest = table->items[i].fire_at_ms;
            }
        }
    }
    return soonest;
}

uint32_t reminders_count_active(const ReminderTable *table) {
    if (table == NULL) {
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < table->count; i++) {
        if (reminder_is_active(table->items[i].status)) {
            n++;
        }
    }
    return n;
}

uint32_t reminders_count_by_status(const ReminderTable *table, ReminderStatus status) {
    uint32_t n = 0;
    for (uint32_t i = 0; table != NULL && i < table->count; i++) {
        n += (table->items[i].status == status) ? 1u : 0u;
    }
    return n;
}

static const ReminderItem *reminders_oldest(const ReminderTable *table, ReminderStatus status) {
    const ReminderItem *oldest = NULL;
    for (uint32_t i = 0; i < table->count; i++) {
        const ReminderItem *item = &table->items[i];
        if (item->status == status && (oldest == NULL || item->fire_at_ms < oldest->fire_at_ms)) {
            oldest = item;
        }
    }
    return oldest;
}

uint64_t reminders_evictable_id(const ReminderTable *table) {
    if (table == NULL || table->count < REMINDERS_MAX_COUNT) {
        return 0;
    }
    const ReminderItem *oldest = reminders_oldest(table, REMINDER_ARCHIVED);
    if (oldest == NULL) {
        oldest = reminders_oldest(table, REMINDER_COMPLETED);
    }
    return (oldest != NULL) ? oldest->id : 0u;
}

static char rem_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool rem_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool rem_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static size_t rem_skip_ws(StrSlice s, size_t pos) {
    while (pos < s.len && rem_is_space(s.ptr[pos])) {
        pos++;
    }
    return pos;
}

static StrSlice rem_trim(StrSlice s) {
    size_t start = rem_skip_ws(s, 0);
    size_t end = s.len;
    while (end > start && rem_is_space(s.ptr[end - 1u])) {
        end--;
    }
    return str_make(s.ptr + start, end - start);
}

static bool rem_ci_eq(StrSlice a, const char *lit) {
    size_t n = strlen(lit);
    if (a.len != n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (rem_lower(a.ptr[i]) != rem_lower(lit[i])) {
            return false;
        }
    }
    return true;
}

static StrSlice rem_next_token(StrSlice s, size_t *pos) {
    size_t start = rem_skip_ws(s, *pos);
    size_t end = start;
    while (end < s.len && !rem_is_space(s.ptr[end])) {
        end++;
    }
    *pos = end;
    return str_make(s.ptr + start, end - start);
}

static bool rem_parse_u64_exact(StrSlice s, uint64_t max_val, uint64_t *out) {
    if (s.len == 0) {
        return false;
    }
    uint64_t v = 0;
    for (size_t i = 0; i < s.len; i++) {
        if (!rem_is_digit(s.ptr[i])) {
            return false;
        }
        uint64_t d = (uint64_t)(s.ptr[i] - '0');
        if (v > (max_val - d) / 10ull) {
            return false;
        }
        v = v * 10ull + d;
    }
    *out = v;
    return true;
}

static bool rem_parse_fixed_digits(const char *p, size_t count, int *out) {
    int v = 0;
    for (size_t i = 0; i < count; i++) {
        if (!rem_is_digit(p[i])) {
            return false;
        }
        v = v * 10 + (p[i] - '0');
    }
    *out = v;
    return true;
}

static bool rem_unit_ms(StrSlice unit, uint64_t *out_ms) {
    if (rem_ci_eq(unit, "s") || rem_ci_eq(unit, "sec") || rem_ci_eq(unit, "secs") ||
        rem_ci_eq(unit, "second") || rem_ci_eq(unit, "seconds")) {
        *out_ms = 1000ull;
        return true;
    }
    if (rem_ci_eq(unit, "m") || rem_ci_eq(unit, "min") || rem_ci_eq(unit, "mins") ||
        rem_ci_eq(unit, "minute") || rem_ci_eq(unit, "minutes")) {
        *out_ms = 60ull * 1000ull;
        return true;
    }
    if (rem_ci_eq(unit, "h") || rem_ci_eq(unit, "hr") || rem_ci_eq(unit, "hrs") ||
        rem_ci_eq(unit, "hour") || rem_ci_eq(unit, "hours")) {
        *out_ms = 60ull * 60ull * 1000ull;
        return true;
    }
    if (rem_ci_eq(unit, "d") || rem_ci_eq(unit, "day") || rem_ci_eq(unit, "days")) {
        *out_ms = 24ull * 60ull * 60ull * 1000ull;
        return true;
    }
    return false;
}

static bool rem_valid_target_ms(int64_t target_ms, int64_t now_wall_ms) {
    if (now_wall_ms <= 0 || target_ms <= now_wall_ms) {
        return false;
    }
    return (target_ms - now_wall_ms) <= REMINDER_MAX_AHEAD_MS;
}

static bool rem_parse_in(StrSlice s, size_t *pos, int64_t now_wall_ms, int64_t *out_ms) {
    size_t cur = *pos;
    StrSlice tok = rem_next_token(s, &cur);
    if (tok.len == 0) {
        return false;
    }
    size_t digits_end = 0;
    while (digits_end < tok.len && rem_is_digit(tok.ptr[digits_end])) {
        digits_end++;
    }
    if (digits_end == 0) {
        return false;
    }
    uint64_t qty = 0;
    if (!rem_parse_u64_exact(str_make(tok.ptr, digits_end), (uint64_t)REMINDER_MAX_AHEAD_MS, &qty) ||
        qty == 0) {
        return false;
    }
    StrSlice unit = str_make(tok.ptr + digits_end, tok.len - digits_end);
    if (unit.len == 0) {
        unit = rem_next_token(s, &cur);
    }
    uint64_t unit_ms = 0;
    if (!rem_unit_ms(unit, &unit_ms)) {
        return false;
    }
    if (qty > (uint64_t)REMINDER_MAX_AHEAD_MS / unit_ms) {
        return false;
    }
    uint64_t delta = qty * unit_ms;
    if (delta > (uint64_t)(INT64_MAX - now_wall_ms)) {
        return false;
    }
    int64_t fire_ms = now_wall_ms + (int64_t)delta;
    if (!rem_valid_target_ms(fire_ms, now_wall_ms)) {
        return false;
    }
    *pos = cur;
    *out_ms = fire_ms;
    return true;
}

static bool rem_parse_clock_token(StrSlice tok, int *out_hour, int *out_min) {
    if (tok.len == 0 || tok.len > 7u) {
        return false;
    }
    bool has_ampm = false;
    bool is_pm = false;
    size_t core_len = tok.len;
    if (tok.len >= 3u) {
        char c1 = rem_lower(tok.ptr[tok.len - 2u]);
        char c2 = rem_lower(tok.ptr[tok.len - 1u]);
        if ((c1 == 'a' || c1 == 'p') && c2 == 'm') {
            has_ampm = true;
            is_pm = (c1 == 'p');
            core_len -= 2u;
        }
    }
    const char *colon = memchr(tok.ptr, ':', core_len);
    int hour = 0;
    int minute = 0;
    if (colon != NULL) {
        size_t hlen = (size_t)(colon - tok.ptr);
        size_t mlen = core_len - hlen - 1u;
        if (hlen == 0 || hlen > 2u || mlen != 2u ||
            !rem_parse_fixed_digits(tok.ptr, hlen, &hour) ||
            !rem_parse_fixed_digits(colon + 1u, 2u, &minute)) {
            return false;
        }
    } else {
        if (core_len == 0 || core_len > 2u || !rem_parse_fixed_digits(tok.ptr, core_len, &hour)) {
            return false;
        }
    }
    if (minute < 0 || minute > 59) {
        return false;
    }
    if (has_ampm) {
        if (hour < 1 || hour > 12) {
            return false;
        }
        if (is_pm && hour < 12) {
            hour += 12;
        } else if (!is_pm && hour == 12) {
            hour = 0;
        }
    } else if (hour < 0 || hour > 23) {
        return false;
    }
    *out_hour = hour;
    *out_min = minute;
    return true;
}

static bool rem_local_tomorrow_ms(int64_t now_wall_ms, int hour, int minute, int64_t *out_ms) {
    time_t secs = (time_t)(now_wall_ms / 1000);
    struct tm t = {0};
    if (localtime_r(&secs, &t) == NULL) {
        return false;
    }
    t.tm_mday += 1;
    t.tm_hour = hour;
    t.tm_min = minute;
    t.tm_sec = 0;
    t.tm_isdst = -1;
    time_t target = mktime(&t);
    if (target == (time_t)-1 || target > (time_t)(INT64_MAX / 1000)) {
        return false;
    }
    int64_t ms = (int64_t)target * 1000;
    if (!rem_valid_target_ms(ms, now_wall_ms)) {
        return false;
    }
    *out_ms = ms;
    return true;
}

int64_t reminder_tomorrow_9am_ms(int64_t now_wall_ms) {
    int64_t ms = 0;
    if (now_wall_ms > 0 && rem_local_tomorrow_ms(now_wall_ms, 9, 0, &ms)) {
        return ms;
    }
    return (now_wall_ms > 0) ? now_wall_ms + 24ll * 60ll * 60ll * 1000ll : 0;
}

static bool rem_parse_tomorrow(StrSlice s, size_t *pos, int64_t now_wall_ms, int64_t *out_ms) {
    size_t cur = *pos;
    size_t look = cur;
    StrSlice next = rem_next_token(s, &look);
    int hour = 9;
    int minute = 0;
    if (rem_ci_eq(next, "at")) {
        StrSlice time_tok = rem_next_token(s, &look);
        if (time_tok.len == 0) {
            return false;
        }
        size_t ampm_look = look;
        StrSlice maybe_ampm = rem_next_token(s, &ampm_look);
        if (rem_ci_eq(maybe_ampm, "am") || rem_ci_eq(maybe_ampm, "pm")) {
            char combined[16];
            if (time_tok.len + 2u >= sizeof(combined)) {
                return false;
            }
            memcpy(combined, time_tok.ptr, time_tok.len);
            memcpy(combined + time_tok.len, maybe_ampm.ptr, 2u);
            combined[time_tok.len + 2u] = '\0';
            if (!rem_parse_clock_token(str_make(combined, time_tok.len + 2u), &hour, &minute)) {
                return false;
            }
            cur = ampm_look;
        } else {
            if (!rem_parse_clock_token(time_tok, &hour, &minute)) {
                return false;
            }
            cur = look;
        }
    }
    if (!rem_local_tomorrow_ms(now_wall_ms, hour, minute, out_ms)) {
        return false;
    }
    *pos = cur;
    return true;
}

static bool rem_parse_iso_datetime(StrSlice date_tok, StrSlice s, size_t *pos, int64_t now_wall_ms,
                                   int64_t *out_ms) {
    if (date_tok.len != 10u || date_tok.ptr[4] != '-' || date_tok.ptr[7] != '-') {
        return false;
    }
    size_t cur = *pos;
    StrSlice time_tok = rem_next_token(s, &cur);
    if (time_tok.len != 5u || time_tok.ptr[2] != ':') {
        return false;
    }
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    if (!rem_parse_fixed_digits(date_tok.ptr, 4u, &year) ||
        !rem_parse_fixed_digits(date_tok.ptr + 5u, 2u, &month) ||
        !rem_parse_fixed_digits(date_tok.ptr + 8u, 2u, &day) ||
        !rem_parse_fixed_digits(time_tok.ptr, 2u, &hour) ||
        !rem_parse_fixed_digits(time_tok.ptr + 3u, 2u, &minute)) {
        return false;
    }
    if (year < 1970 || year > 2200 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        return false;
    }
    struct tm t = {0};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min = minute;
    t.tm_sec = 0;
    t.tm_isdst = -1;
    time_t target = mktime(&t);
    if (target == (time_t)-1 || target > (time_t)(INT64_MAX / 1000)) {
        return false;
    }
    struct tm check = {0};
    if (localtime_r(&target, &check) == NULL || check.tm_year != year - 1900 ||
        check.tm_mon != month - 1 || check.tm_mday != day ||
        check.tm_hour != hour || check.tm_min != minute) {
        return false;
    }
    int64_t ms = (int64_t)target * 1000;
    if (!rem_valid_target_ms(ms, now_wall_ms)) {
        return false;
    }
    *pos = cur;
    *out_ms = ms;
    return true;
}

bool reminder_parse_time(StrSlice input, int64_t now_wall_ms, int64_t *out_fire_at_ms,
                         StrSlice *out_rest) {
    if (out_fire_at_ms == NULL || now_wall_ms <= 0 ||
        (input.ptr == NULL && input.len > 0)) {
        return false;
    }
    if (input.len > 0 && !utf8_is_valid(input.ptr, input.len)) {
        return false;
    }
    size_t pos = 0;
    StrSlice tok = rem_next_token(input, &pos);
    if (tok.len == 0) {
        return false;
    }
    int64_t fire_ms = 0;
    bool ok = false;
    if (rem_ci_eq(tok, "in")) {
        ok = rem_parse_in(input, &pos, now_wall_ms, &fire_ms);
    } else if (rem_ci_eq(tok, "tomorrow")) {
        ok = rem_parse_tomorrow(input, &pos, now_wall_ms, &fire_ms);
    } else {
        ok = rem_parse_iso_datetime(tok, input, &pos, now_wall_ms, &fire_ms);
    }
    if (!ok) {
        return false;
    }
    *out_fire_at_ms = fire_ms;
    if (out_rest != NULL) {
        size_t rest_start = rem_skip_ws(input, pos);
        *out_rest = rem_trim(str_make(input.ptr + rest_start, input.len - rest_start));
    }
    return true;
}

bool reminder_is_command(StrSlice input) {
    StrSlice trimmed = rem_trim(input);
    if (trimmed.len < 7u) {
        return false;
    }
    if (!rem_ci_eq(str_make(trimmed.ptr, 7u), "/remind")) {
        return false;
    }
    return trimmed.len == 7u || rem_is_space(trimmed.ptr[7]);
}

static bool rem_is_unclear_unit(StrSlice word) {
    static const char *const WORDS[] = {"w", "wk", "wks", "week", "weeks", "mo", "month", "months",
                                        "y", "yr", "yrs", "year", "years", "am", "pm", "o'clock"};
    for (size_t i = 0; i < sizeof(WORDS) / sizeof(WORDS[0]); i++) {
        if (rem_ci_eq(word, WORDS[i])) {
            return true;
        }
    }
    return false;
}

static bool rem_parse_bare_minutes(StrSlice s, size_t *pos, int64_t now_wall_ms, int64_t *out_ms) {
    size_t cur = *pos;
    StrSlice number = rem_next_token(s, &cur);
    size_t look = cur;
    StrSlice word = rem_next_token(s, &look);
    const uint64_t minute_ms = 60ull * 1000ull;
    uint64_t unit_ms = 0;
    uint64_t qty = 0;
    if (rem_unit_ms(word, &unit_ms) || rem_is_unclear_unit(word) ||
        !rem_parse_u64_exact(number, (uint64_t)REMINDER_MAX_AHEAD_MS / minute_ms, &qty) || qty == 0) {
        return false;
    }
    *pos = cur;
    *out_ms = now_wall_ms + (int64_t)(qty * minute_ms);
    return true;
}

static bool rem_parse_short(StrSlice s, int64_t now_wall_ms, int64_t *out_ms, StrSlice *out_rest) {
    if (now_wall_ms <= 0 || now_wall_ms > INT64_MAX - REMINDER_MAX_AHEAD_MS) {
        return false;
    }
    size_t pos = 0;
    size_t look = 0;
    if (rem_ci_eq(rem_next_token(s, &look), "in")) {
        pos = look;
    }
    if (!rem_parse_in(s, &pos, now_wall_ms, out_ms) && !rem_parse_bare_minutes(s, &pos, now_wall_ms, out_ms)) {
        return false;
    }
    *out_rest = rem_trim(str_make(s.ptr + pos, s.len - pos));
    return true;
}

bool reminder_parse_command(StrSlice input, int64_t now_wall_ms, ReminderParsed *out) {
    if (out == NULL || !reminder_is_command(input) || !utf8_is_valid(input.ptr, input.len)) {
        return false;
    }
    size_t pos = 0;
    StrSlice cmd = rem_next_token(input, &pos);
    if (!rem_ci_eq(cmd, "/remind")) {
        return false;
    }
    size_t after_me = pos;
    if (rem_ci_eq(rem_next_token(input, &after_me), "me")) {
        pos = after_me;
    }
    StrSlice rest_in = str_make(input.ptr + pos, input.len - pos);
    int64_t fire_ms = 0;
    StrSlice text = {0};
    if (!reminder_parse_time(rest_in, now_wall_ms, &fire_ms, &text) &&
        !rem_parse_short(rest_in, now_wall_ms, &fire_ms, &text)) {
        return false;
    }
    if (text.len == 0 || text.len > REMINDER_MAX_TEXT_BYTES || str_has_control_chars(text, false)) {
        return false;
    }
    out->fire_at_ms = fire_ms;
    out->text = text;
    return true;
}
