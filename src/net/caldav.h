#ifndef CLACK_NET_CALDAV_H
#define CLACK_NET_CALDAV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/calendar.h"
#include "core/err.h"
#include "core/str.h"

#define CALDAV_MAX_URL_BYTES      512u
#define CALDAV_MAX_RESPONSE_BYTES (512u * 1024u)

typedef struct {
    StrSlice url;
    StrSlice username;
    StrSlice password;
    int64_t range_start_unix_s;
    int64_t range_end_unix_s;
} CaldavConfig;

ErrCode caldav_validate_url(StrSlice url, char out_host[256], uint16_t *out_port,
                            char out_path[512]);

ErrCode caldav_parse_multistatus(StrSlice xml, CalendarSchedule *out_sched);

ErrCode caldav_sync(const CaldavConfig *cfg, CalendarSchedule *out_sched);

#endif
