#ifndef CLACK_PLATFORM_PLAT_TIME_H
#define CLACK_PLATFORM_PLAT_TIME_H

// Calendar time helpers (Part 17). struct tm's tm_gmtoff is a BSD/glibc
// extension (hidden by strict POSIX builds on Linux, absent on Windows), so
// the UTC offset is computed from localtime and gmtime instead.

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

// Thread-safe localtime_r / gmtime_r (localtime_s / gmtime_s on Windows).
bool plat_localtime(time_t t, struct tm *out);
bool plat_gmtime(time_t t, struct tm *out);

// Difference between two broken-down times of the same instant, in
// seconds (local - utc). Pure; exposed for tests.
int32_t plat_tm_offset_seconds(const struct tm *local, const struct tm *utc);
// This computer's offset from UTC at time t (e.g. -10800 for UTC-3).
int32_t plat_utc_offset_seconds(time_t t);

#endif
