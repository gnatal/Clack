#ifndef CLACK_PLATFORM_PLAT_TIME_H
#define CLACK_PLATFORM_PLAT_TIME_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

bool plat_localtime(time_t t, struct tm *out);
bool plat_gmtime(time_t t, struct tm *out);
bool plat_tm_to_utc_seconds(const struct tm *utc, int64_t *out_seconds);

int32_t plat_tm_offset_seconds(const struct tm *local, const struct tm *utc);
int32_t plat_utc_offset_seconds(time_t t);

#endif
