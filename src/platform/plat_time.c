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

bool plat_tm_to_utc_seconds(const struct tm *utc, int64_t *out_seconds) {
    if (utc == NULL || out_seconds == NULL) {
        return false;
    }
    int64_t y = (int64_t)utc->tm_year + 1900;
    int64_t m = (int64_t)utc->tm_mon + 1;
    int64_t d = (int64_t)utc->tm_mday;
    if (y < 1900 || y > 9999 || m < 1 || m > 12 || d < 1 || d > 31 || utc->tm_hour < 0 || utc->tm_hour > 23 ||
        utc->tm_min < 0 || utc->tm_min > 59 || utc->tm_sec < 0 || utc->tm_sec > 60) {
        return false;
    }
    y -= (m <= 2) ? 1 : 0;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    *out_seconds = days * 86400 + (int64_t)utc->tm_hour * 3600 + (int64_t)utc->tm_min * 60 + (int64_t)utc->tm_sec;
    return true;
}

int32_t plat_tm_offset_seconds(const struct tm *local, const struct tm *utc) {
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
