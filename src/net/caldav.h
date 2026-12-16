#ifndef CLACK_NET_CALDAV_H
#define CLACK_NET_CALDAV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/calendar.h"
#include "core/err.h"
#include "core/str.h"

// Opt-in CalDAV network sync & XML/ICS response parser (Part 20).
//
// Security boundaries:
//   - HTTPS only (TLS 1.3 with system root verification via tls_use_system_roots).
//   - Validates URLs against SSRF (blocks loopback, link-local, RFC 1918, and
//     non-HTTPS schemes using the same policy as link unfurling).
//   - Bounds HTTP response bodies to CALDAV_MAX_RESPONSE_BYTES (512 KiB).
//   - Credentials (username / app password) are never logged or persisted in
//     plaintext by this module.

#define CALDAV_MAX_URL_BYTES      512u
#define CALDAV_MAX_RESPONSE_BYTES (512u * 1024u)

typedef struct {
    StrSlice url;       // https://host[:port]/path/to/calendar/
    StrSlice username;  // Optional HTTP Basic auth user.
    StrSlice password;  // Optional HTTP Basic auth password (SECRET: never logged).
    int64_t range_start_unix_s;
    int64_t range_end_unix_s;
} CaldavConfig;

// Validates a CalDAV endpoint URL (must be https://, no credentials in URL,
// no control chars, valid host, port in 1..65535).
ErrCode caldav_validate_url(StrSlice url, char out_host[256], uint16_t *out_port,
                            char out_path[512]);

// Parses a CalDAV XML <multistatus> response body (containing one or more
// <calendar-data> elements with embedded VCALENDAR/VEVENT payloads) and merges
// all valid events into out_sched (sorted chronologically).
ErrCode caldav_parse_multistatus(StrSlice xml, CalendarSchedule *out_sched);

// Performs a bounded HTTPS CalDAV REPORT (calendar-query) request against
// cfg->url and populates out_sched. Returns ERR_UNAVAILABLE if built without
// OpenSSL, or ERR_FORBIDDEN if the URL fails SSRF validation.
ErrCode caldav_sync(const CaldavConfig *cfg, CalendarSchedule *out_sched);

#endif
