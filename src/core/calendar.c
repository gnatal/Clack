#include "core/calendar.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/unicode.h"

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool parse_digits(const char *p, size_t n, int *out) {
    int val = 0;
    for (size_t i = 0; i < n; i++) {
        if (!is_digit(p[i])) {
            return false;
        }
        val = val * 10 + (p[i] - '0');
    }
    *out = val;
    return true;
}

// Howard Hinnant's civil-from-days inverse (UTC seconds since 1970-01-01).
static int64_t days_from_civil(int y, int m, int d) {
    y -= (m <= 2) ? 1 : 0;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

// Parses YYYYMMDDTHHMMSS[Z] (or YYYYMMDD date-only).
static bool parse_ics_timestamp(StrSlice val, int64_t *out_unix_s) {
    if (val.ptr == NULL || val.len < 8u) {
        return false;
    }
    int year = 0, mon = 0, day = 0;
    if (!parse_digits(val.ptr, 4, &year) ||
        !parse_digits(val.ptr + 4, 2, &mon) ||
        !parse_digits(val.ptr + 6, 2, &day)) {
        return false;
    }
    if (year < 1970 || year > 2100 || mon < 1 || mon > 12 || day < 1 || day > 31) {
        return false;
    }
    int hour = 0, min = 0, sec = 0;
    if (val.len >= 15u && val.ptr[8] == 'T') {
        if (!parse_digits(val.ptr + 9, 2, &hour) ||
            !parse_digits(val.ptr + 11, 2, &min) ||
            !parse_digits(val.ptr + 13, 2, &sec)) {
            return false;
        }
        if (hour > 23 || min > 59 || sec > 60) {
            return false;
        }
    }
    int64_t days = days_from_civil(year, mon, day);
    *out_unix_s = days * 86400 + (int64_t)hour * 3600 + (int64_t)min * 60 + (int64_t)sec;
    return true;
}

static bool has_prefix_ci(const char *s, size_t len, const char *prefix) {
    size_t plen = strlen(prefix);
    if (len < plen) {
        return false;
    }
    for (size_t i = 0; i < plen; i++) {
        char a = s[i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') {
            a = (char)(a + ('a' - 'A'));
        }
        if (b >= 'A' && b <= 'Z') {
            b = (char)(b + ('a' - 'A'));
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

// Extracts the first clack:// or https:// URL from a property value.
static bool extract_meeting_url(StrSlice text, char out[CALENDAR_URL_BYTES]) {
    if (text.ptr == NULL || text.len < 8u) {
        return false;
    }
    for (size_t i = 0; i + 8u <= text.len; i++) {
        bool is_match = has_prefix_ci(&text.ptr[i], text.len - i, "clack://") ||
                        has_prefix_ci(&text.ptr[i], text.len - i, "https://");
        if (!is_match) {
            continue;
        }
        size_t end = i;
        while (end < text.len) {
            unsigned char c = (unsigned char)text.ptr[end];
            if (c <= 0x20u || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\') {
                break;
            }
            end++;
        }
        size_t ulen = end - i;
        if (ulen >= 10u && ulen < CALENDAR_URL_BYTES && utf8_is_valid(&text.ptr[i], ulen)) {
            memcpy(out, &text.ptr[i], ulen);
            out[ulen] = '\0';
            return true;
        }
    }
    return false;
}

static void copy_unescaped_summary(StrSlice val, char out[CALENDAR_SUMMARY_BYTES]) {
    size_t w = 0;
    for (size_t i = 0; i < val.len && w + 1u < CALENDAR_SUMMARY_BYTES; i++) {
        char c = val.ptr[i];
        if (c == '\\' && i + 1u < val.len) {
            char next = val.ptr[i + 1u];
            if (next == 'n' || next == 'N') {
                out[w++] = ' ';
                i++;
                continue;
            }
            if (next == ',' || next == ';' || next == '\\') {
                out[w++] = next;
                i++;
                continue;
            }
        }
        if ((unsigned char)c >= 0x20u && (unsigned char)c != 0x7Fu) {
            out[w++] = c;
        }
    }
    out[w] = '\0';
    if (!utf8_is_valid(out, w)) {
        out[0] = '\0';
    }
}

static bool prop_name_eq(StrSlice name, const char *target) {
    size_t tlen = strlen(target);
    return name.len == tlen && has_prefix_ci(name.ptr, name.len, target);
}

static void sort_events(CalendarSchedule *sched) {
    for (uint32_t i = 1; i < sched->count; i++) {
        CalendarEvent key = sched->events[i];
        uint32_t j = i;
        while (j > 0 && sched->events[j - 1u].start_unix_s > key.start_unix_s) {
            sched->events[j] = sched->events[j - 1u];
            j--;
        }
        sched->events[j] = key;
    }
}

ErrCode calendar_parse_ics(StrSlice ics_text, CalendarSchedule *out_sched) {
    if (out_sched == NULL) {
        return ERR_INVALID_ARG;
    }
    memset(out_sched, 0, sizeof(*out_sched));
    if (ics_text.len == 0) {
        return ERR_OK;
    }
    if (ics_text.ptr == NULL) {
        return ERR_INVALID_ARG;
    }
    if (ics_text.len > CALENDAR_MAX_ICS_BYTES) {
        return ERR_FRAME_TOO_LARGE;
    }

    char line_buf[2048];
    bool in_event = false;
    CalendarEvent cur = {0};
    bool has_start = false;
    size_t pos = 0;

    while (pos < ics_text.len) {
        // Read one logical line (with RFC 5545 folding: CRLF/LF + space/tab).
        size_t line_len = 0;
        while (pos < ics_text.len) {
            size_t seg_start = pos;
            while (pos < ics_text.len && ics_text.ptr[pos] != '\n' && ics_text.ptr[pos] != '\r') {
                pos++;
            }
            size_t seg_len = pos - seg_start;
            size_t copy = seg_len;
            if (line_len + copy >= sizeof(line_buf)) {
                copy = sizeof(line_buf) - 1u - line_len;
            }
            if (copy > 0) {
                memcpy(&line_buf[line_len], &ics_text.ptr[seg_start], copy);
                line_len += copy;
            }
            if (pos < ics_text.len && ics_text.ptr[pos] == '\r') {
                pos++;
            }
            if (pos < ics_text.len && ics_text.ptr[pos] == '\n') {
                pos++;
            }
            // Folded continuation line?
            if (pos < ics_text.len && (ics_text.ptr[pos] == ' ' || ics_text.ptr[pos] == '\t')) {
                pos++;
                continue;
            }
            break;
        }
        line_buf[line_len] = '\0';
        if (line_len == 0) {
            continue;
        }

        // Split into property name (before ';' or ':') and value (after ':').
        size_t colon = 0;
        while (colon < line_len && line_buf[colon] != ':') {
            colon++;
        }
        if (colon == 0 || colon >= line_len) {
            continue;
        }
        size_t semi = 0;
        while (semi < colon && line_buf[semi] != ';') {
            semi++;
        }
        StrSlice prop = str_make(line_buf, semi);
        StrSlice val = str_make(&line_buf[colon + 1u], line_len - colon - 1u);

        if (prop_name_eq(prop, "BEGIN") && prop_name_eq(val, "VEVENT")) {
            in_event = true;
            memset(&cur, 0, sizeof(cur));
            has_start = false;
            continue;
        }
        if (prop_name_eq(prop, "END") && prop_name_eq(val, "VEVENT")) {
            if (in_event && has_start && out_sched->count < CALENDAR_MAX_EVENTS) {
                if (cur.end_unix_s <= cur.start_unix_s) {
                    cur.end_unix_s = cur.start_unix_s + 1800;  // Default 30m duration.
                }
                if (cur.summary[0] == '\0') {
                    snprintf(cur.summary, sizeof(cur.summary), "Meeting");
                }
                out_sched->events[out_sched->count++] = cur;
            }
            in_event = false;
            continue;
        }
        if (!in_event) {
            continue;
        }
        if (prop_name_eq(prop, "SUMMARY")) {
            copy_unescaped_summary(val, cur.summary);
        } else if (prop_name_eq(prop, "DTSTART")) {
            if (parse_ics_timestamp(val, &cur.start_unix_s)) {
                has_start = true;
            }
        } else if (prop_name_eq(prop, "DTEND")) {
            parse_ics_timestamp(val, &cur.end_unix_s);
        } else if (prop_name_eq(prop, "URL") || prop_name_eq(prop, "LOCATION") ||
                   prop_name_eq(prop, "DESCRIPTION")) {
            if (!cur.has_meeting_url && extract_meeting_url(val, cur.meeting_url)) {
                cur.has_meeting_url = true;
            }
        }
    }
    sort_events(out_sched);
    return ERR_OK;
}

ErrCode calendar_load_file(const char *path, CalendarSchedule *out_sched) {
    if (path == NULL || path[0] == '\0' || out_sched == NULL) {
        return ERR_INVALID_ARG;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return ERR_IO;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return ERR_IO;
    }
    long sz = ftell(f);
    if (sz < 0 || (size_t)sz > CALENDAR_MAX_ICS_BYTES) {
        fclose(f);
        return (sz < 0) ? ERR_IO : ERR_FRAME_TOO_LARGE;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return ERR_IO;
    }
    size_t len = (size_t)sz;
    char *buf = malloc(len + 1u);
    if (buf == NULL) {
        fclose(f);
        return ERR_OUT_OF_MEMORY;
    }
    size_t n = (len > 0) ? fread(buf, 1u, len, f) : 0u;
    fclose(f);
    if (n != len) {
        free(buf);
        return ERR_IO;
    }
    buf[len] = '\0';
    ErrCode err = calendar_parse_ics(str_make(buf, len), out_sched);
    free(buf);
    return err;
}

const CalendarEvent *calendar_find_active(const CalendarSchedule *sched, int64_t now_unix_s) {
    if (sched == NULL) {
        return NULL;
    }
    for (uint32_t i = 0; i < sched->count; i++) {
        if (sched->events[i].start_unix_s <= now_unix_s &&
            now_unix_s < sched->events[i].end_unix_s) {
            return &sched->events[i];
        }
    }
    return NULL;
}

uint32_t calendar_upcoming(const CalendarSchedule *sched, int64_t now_unix_s,
                           CalendarEvent *out_events, uint32_t max_out) {
    if (sched == NULL || out_events == NULL || max_out == 0) {
        return 0;
    }
    uint32_t written = 0;
    for (uint32_t i = 0; i < sched->count && written < max_out; i++) {
        if (sched->events[i].end_unix_s > now_unix_s) {
            out_events[written++] = sched->events[i];
        }
    }
    return written;
}
