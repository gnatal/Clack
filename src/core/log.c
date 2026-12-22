#include "core/log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_log_level = LOG_LEVEL_INFO;
static atomic_int g_log_format = LOG_FORMAT_TEXT;

void log_set_level(LogLevel level) {
    atomic_store(&g_log_level, (int)level);
}

void log_set_format(LogFormat format) {
    atomic_store(&g_log_format, (int)format);
}

LogFormat log_get_format(void) {
    return (LogFormat)atomic_load(&g_log_format);
}

static const char *log_level_name(LogLevel level) {
    switch (level) {
    case LOG_LEVEL_DEBUG: return "DEBUG";
    case LOG_LEVEL_INFO:  return "INFO ";
    case LOG_LEVEL_WARN:  return "WARN ";
    case LOG_LEVEL_ERROR: return "ERROR";
    }
    return "?????";
}

static const char *log_level_json(LogLevel level) {
    switch (level) {
    case LOG_LEVEL_DEBUG: return "debug";
    case LOG_LEVEL_INFO:  return "info";
    case LOG_LEVEL_WARN:  return "warn";
    case LOG_LEVEL_ERROR: return "error";
    }
    return "unknown";
}

static const char *log_basename(const char *path) {
    if (path == NULL) {
        return "";
    }
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *sep = slash;
    if (backslash != NULL && (sep == NULL || backslash > sep)) {
        sep = backslash;
    }
    return (sep != NULL) ? sep + 1 : path;
}

static int64_t log_wall_clock_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static void log_format_utc_iso8601(int64_t wall_ms, char out[32]) {
    uint64_t ms_total = (wall_ms > 0) ? (uint64_t)wall_ms : 0u;
    int64_t secs = (int64_t)(ms_total / 1000u);
    uint32_t ms = (uint32_t)(ms_total % 1000u);
    int64_t z = secs / 86400 + 719468;
    int64_t rem = secs % 86400;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint64_t doe = (uint64_t)(z - era * 146097);
    uint64_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int64_t y = (int64_t)yoe + era * 400;
    uint64_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint64_t mp = (5u * doy + 2u) / 153u;
    uint32_t d = (uint32_t)(doy - (153u * mp + 2u) / 5u + 1u);
    uint32_t m = (mp < 10u) ? (uint32_t)(mp + 3u) : (uint32_t)(mp - 9u);
    y += (m <= 2u) ? 1 : 0;
    uint32_t hour = (uint32_t)(rem / 3600);
    uint32_t min = (uint32_t)((rem % 3600) / 60);
    uint32_t sec = (uint32_t)(rem % 60);
    if (y < 0 || y > 9999) {
        y = (y < 0) ? 0 : 9999;
    }
    int n = snprintf(out, 32u, "%04lld-%02u-%02uT%02u:%02u:%02u.%03uZ", (long long)y, m, d, hour, min, sec, ms);
    if (n < 0 || n >= 32) {
        memcpy(out, "0000-00-00T00:00:00.000Z", sizeof("0000-00-00T00:00:00.000Z"));
    }
}

static void log_append_raw(char *out, size_t limit, size_t *pos, const char *text, size_t len) {
    if (*pos >= limit) {
        return;
    }
    size_t avail = limit - *pos;
    size_t take = (len < avail) ? len : avail;
    if (take > 0) {
        memcpy(out + *pos, text, take);
        *pos += take;
    }
}

static void log_append_json_str(char *out, size_t limit, size_t *pos, const char *text) {
    if (text == NULL) {
        return;
    }
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0' && *pos < limit; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            char esc[2] = {'\\', (char)c};
            if (*pos + 2u > limit) {
                break;
            }
            log_append_raw(out, limit, pos, esc, 2u);
        } else if (c == '\b' || c == '\f' || c == '\n' || c == '\r' || c == '\t') {
            char code = (c == '\b') ? 'b' : (c == '\f') ? 'f' : (c == '\n') ? 'n' : (c == '\r') ? 'r' : 't';
            char esc[2] = {'\\', code};
            if (*pos + 2u > limit) {
                break;
            }
            log_append_raw(out, limit, pos, esc, 2u);
        } else if (c < 0x20u) {
            char esc[7];
            int n = snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
            if (n != 6 || *pos + 6u > limit) {
                break;
            }
            log_append_raw(out, limit, pos, esc, 6u);
        } else {
            out[*pos] = (char)c;
            (*pos)++;
        }
    }
}

size_t log_format_json(int64_t wall_ms, LogLevel level, const char *file, int line, const char *message,
                       char *out, size_t out_cap) {
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    if (out_cap < 4u) {
        out[0] = '\0';
        return 0;
    }
    char ts[32];
    log_format_utc_iso8601(wall_ms, ts);
    size_t body_limit = out_cap - 4u;
    size_t pos = 0;
    char prefix[128];
    int pn = snprintf(prefix, sizeof(prefix), "{\"ts\":\"%s\",\"level\":\"%s\",\"file\":\"", ts,
                      log_level_json(level));
    if (pn > 0) {
        log_append_raw(out, body_limit, &pos, prefix, (size_t)pn);
    }
    log_append_json_str(out, body_limit, &pos, log_basename(file));
    char mid[48];
    int mn = snprintf(mid, sizeof(mid), "\",\"line\":%d,\"msg\":\"", line);
    if (mn > 0) {
        log_append_raw(out, body_limit, &pos, mid, (size_t)mn);
    }
    log_append_json_str(out, body_limit, &pos, message);
    static const char suffix[] = "\"}\n";
    memcpy(out + pos, suffix, sizeof(suffix));
    return pos + sizeof(suffix) - 1u;
}

void log_write(LogLevel level, const char *file, int line, const char *fmt, ...) {
    if ((int)level < atomic_load(&g_log_level)) {
        return;
    }
    char message[512];
    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);
    if (written < 0) {
        return;
    }
    if ((LogFormat)atomic_load(&g_log_format) == LOG_FORMAT_JSON) {
        char json_line[1280];
        size_t len = log_format_json(log_wall_clock_ms(), level, file, line, message, json_line, sizeof(json_line));
        if (len > 0) {
            pthread_mutex_lock(&g_log_mutex);
            (void)fwrite(json_line, 1u, len, stderr);
            pthread_mutex_unlock(&g_log_mutex);
        }
        return;
    }

    pthread_mutex_lock(&g_log_mutex);
    fprintf(stderr, "[%s] %s:%d: %s\n", log_level_name(level), log_basename(file), line, message);
    pthread_mutex_unlock(&g_log_mutex);
}
