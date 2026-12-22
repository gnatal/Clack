#ifndef CLACK_CORE_LOG_H
#define CLACK_CORE_LOG_H

#include <stddef.h>
#include <stdint.h>

#include "core/compat.h"

typedef enum {
    LOG_LEVEL_DEBUG = 0,
    LOG_LEVEL_INFO,
    LOG_LEVEL_WARN,
    LOG_LEVEL_ERROR,
} LogLevel;

typedef enum {
    LOG_FORMAT_TEXT = 0,
    LOG_FORMAT_JSON,
} LogFormat;

void log_set_level(LogLevel level);
void log_set_format(LogFormat format);
LogFormat log_get_format(void);

size_t log_format_json(int64_t wall_ms, LogLevel level, const char *file, int line, const char *message,
                       char *out, size_t out_cap);

CLACK_PRINTF(4, 5)
void log_write(LogLevel level, const char *file, int line, const char *fmt, ...);

#define LOG_DEBUG(...) log_write(LOG_LEVEL_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_INFO(...)  log_write(LOG_LEVEL_INFO, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_WARN(...)  log_write(LOG_LEVEL_WARN, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_ERROR(...) log_write(LOG_LEVEL_ERROR, __FILE__, __LINE__, __VA_ARGS__)

#endif
