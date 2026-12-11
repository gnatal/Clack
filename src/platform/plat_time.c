#include "platform/plat_time.h"

bool plat_localtime(time_t t, struct tm *out) {
#if defined(_WIN32)
    return localtime_s(out, &t) == 0;
#else
    return localtime_r(&t, out) != NULL;
#endif
}

bool plat_gmtime(time_t t, struct tm *out) {
#if defined(_WIN32)
    return gmtime_s(out, &t) == 0;
#else
    return gmtime_r(&t, out) != NULL;
#endif
}

int32_t plat_tm_offset_seconds(const struct tm *local, const struct tm *utc) {
    // Both describe one instant, so they are at most one calendar day apart:
    // a year change means the day of year wrapped around.
    int32_t days = 0;
    if (local->tm_year != utc->tm_year) {
        days = (local->tm_year > utc->tm_year) ? 1 : -1;
    } else {
        days = (int32_t)(local->tm_yday - utc->tm_yday);
    }
    int32_t hours = (int32_t)(local->tm_hour - utc->tm_hour);
    int32_t minutes = (int32_t)(local->tm_min - utc->tm_min);
    int32_t seconds = (int32_t)(local->tm_sec - utc->tm_sec);
    return ((days * 24 + hours) * 60 + minutes) * 60 + seconds;
}

int32_t plat_utc_offset_seconds(time_t t) {
    struct tm local = {0};
    struct tm utc = {0};
    if (!plat_localtime(t, &local) || !plat_gmtime(t, &utc)) {
        return 0;
    }
    return plat_tm_offset_seconds(&local, &utc);
}
