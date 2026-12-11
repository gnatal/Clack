#ifndef CLACK_PLATFORM_PLAT_PROC_H
#define CLACK_PLATFORM_PLAT_PROC_H

// Helper processes and process-wide server setup (Part 17).

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"

// A child started by plat_spawn. Zero-initialised means "none".
typedef struct {
    int64_t pid;  // POSIX pid; 0 = no child.
} PlatChild;

// Starts argv[0] (looked up in PATH) with exactly these arguments: no shell
// ever sees them, so text inside an argument can never become a command.
// argv must end with NULL. POSIX only (posix_spawnp); ERR_UNAVAILABLE on
// Windows, whose integrations use Win32 APIs directly instead of helpers.
ErrCode plat_spawn(const char *const argv[], PlatChild *out_child);
// Non-blocking reap: true once the child has exited (and clears it).
bool plat_child_reap(PlatChild *child);
// Blocking wait (tests). The exit status, or -1 if it did not exit normally.
int plat_child_wait(PlatChild *child);

// Process-wide setup for a long-running server: ignore SIGPIPE and raise
// the open-file limit to 4096 where the OS has such limits (POSIX); starts
// Winsock on Windows. Safe to call more than once.
void plat_server_process_setup(void);

#endif
