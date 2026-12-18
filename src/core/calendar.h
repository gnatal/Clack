#ifndef CLACK_CORE_CALENDAR_H
#define CLACK_CORE_CALENDAR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define CALENDAR_MAX_ICS_BYTES     (512u * 1024u)
#define CALENDAR_MAX_EVENTS        64u
#define CALENDAR_SUMMARY_BYTES     128u
#define CALENDAR_URL_BYTES         256u

typedef struct {
    char summary[CALENDAR_SUMMARY_BYTES];
    char meeting_url[CALENDAR_URL_BYTES];
    int64_t start_unix_s;
    int64_t end_unix_s;
    bool has_meeting_url;
} CalendarEvent;

typedef struct {
    CalendarEvent events[CALENDAR_MAX_EVENTS];
    uint32_t count;
} CalendarSchedule;

ErrCode calendar_parse_ics(StrSlice ics_text, CalendarSchedule *out_sched);

ErrCode calendar_load_file(const char *path, CalendarSchedule *out_sched);

const CalendarEvent *calendar_find_active(const CalendarSchedule *sched, int64_t now_unix_s);

uint32_t calendar_upcoming(const CalendarSchedule *sched, int64_t now_unix_s,
                           CalendarEvent *out_events, uint32_t max_out);

#endif
