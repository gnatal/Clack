#include "core/log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_log_level = LOG_LEVEL_INFO;

void log_set_level(LogLevel level) {
    atomic_store(&g_log_level, (int)level);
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

// Strips directories so logs show "transport.c" rather than an absolute path.
static const char *log_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return (slash != NULL) ? slash + 1 : path;
}

void log_write(LogLevel level, const char *file, int line, const char *fmt, ...) {
    if ((int)level < atomic_load(&g_log_level)) {
        return;
    }
    // Format outside the lock so slow formatting never blocks other threads.
    char message[512];
    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);
    if (written < 0) {
        return;
    }

    pthread_mutex_lock(&g_log_mutex);
    fprintf(stderr, "[%s] %s:%d: %s\n", log_level_name(level), log_basename(file), line, message);
    pthread_mutex_unlock(&g_log_mutex);
}
