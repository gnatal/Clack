#ifndef CLACK_PLATFORM_PLAT_PROC_H
#define CLACK_PLATFORM_PLAT_PROC_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

typedef struct {
    int64_t pid;
} PlatChild;

ErrCode plat_spawn(const char *const argv[], PlatChild *out_child);
bool plat_child_reap(PlatChild *child);
int plat_child_wait(PlatChild *child);

typedef struct {
    ByteSlice input;
    char *out;
    size_t out_cap;
    uint32_t timeout_ms;
    const atomic_bool *should_cancel;
} PlatFilterRun;

bool plat_find_program(const char *name, char *out, size_t cap);
ErrCode plat_run_filter(const char *const argv[], const PlatFilterRun *run, size_t *out_len);

void plat_server_process_setup(void);

#endif
