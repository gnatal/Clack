#ifndef CLACK_PLATFORM_PLAT_PROC_H
#define CLACK_PLATFORM_PLAT_PROC_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"

typedef struct {
    int64_t pid;
} PlatChild;

ErrCode plat_spawn(const char *const argv[], PlatChild *out_child);
bool plat_child_reap(PlatChild *child);
int plat_child_wait(PlatChild *child);

void plat_server_process_setup(void);

#endif
