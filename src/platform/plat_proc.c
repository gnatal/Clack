#include "platform/plat_proc.h"

#include <stddef.h>

#if defined(_WIN32)
#include "platform/plat_net.h"
#else
#include <signal.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
extern char **environ;
#endif

#if defined(_WIN32)

ErrCode plat_spawn(const char *const argv[], PlatChild *out_child) {
    (void)argv;
    if (out_child != NULL) {
        out_child->pid = 0;
    }
    return ERR_UNAVAILABLE;
}

bool plat_child_reap(PlatChild *child) {
    if (child != NULL) {
        child->pid = 0;
    }
    return true;
}

int plat_child_wait(PlatChild *child) {
    if (child != NULL) {
        child->pid = 0;
    }
    return -1;
}

void plat_server_process_setup(void) {
    (void)plat_net_init();
}

#else

ErrCode plat_spawn(const char *const argv[], PlatChild *out_child) {
    if (argv == NULL || argv[0] == NULL || out_child == NULL) {
        return ERR_INVALID_ARG;
    }
    out_child->pid = 0;
    pid_t pid = 0;
    // posix_spawnp's argv is `char *const[]` for historical reasons; it
    // never writes through it.
    char *const *args = (char *const *)argv;
    if (posix_spawnp(&pid, argv[0], NULL, NULL, args, environ) != 0) {
        return ERR_UNAVAILABLE;  // Helper not installed.
    }
    out_child->pid = (int64_t)pid;
    return ERR_OK;
}

bool plat_child_reap(PlatChild *child) {
    if (child == NULL || child->pid <= 0) {
        return true;
    }
    if (waitpid((pid_t)child->pid, NULL, WNOHANG) != 0) {
        child->pid = 0;  // Exited, or already reaped elsewhere.
        return true;
    }
    return false;
}

int plat_child_wait(PlatChild *child) {
    if (child == NULL || child->pid <= 0) {
        return -1;
    }
    int status = 0;
    pid_t rc = waitpid((pid_t)child->pid, &status, 0);
    child->pid = 0;
    if (rc < 0 || !WIFEXITED(status)) {
        return -1;
    }
    return WEXITSTATUS(status);
}

void plat_server_process_setup(void) {
    // A client vanishing mid-write must not kill the server.
    signal(SIGPIPE, SIG_IGN);
    struct rlimit rl = {0};
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < 4096u) {
        rlim_t target = 4096u;
        if (rl.rlim_max != RLIM_INFINITY && target > rl.rlim_max) {
            target = rl.rlim_max;
        }
        rl.rlim_cur = target;
        (void)setrlimit(RLIMIT_NOFILE, &rl);
    }
}

#endif
