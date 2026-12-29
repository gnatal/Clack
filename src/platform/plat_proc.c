#include "platform/plat_proc.h"

#include <stddef.h>

#if defined(_WIN32)
#include "platform/plat_net.h"
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
extern char **environ;

#define PROC_POLL_MS 20
#if defined(MSG_NOSIGNAL)
#define PROC_SEND_FLAGS MSG_NOSIGNAL
#else
#define PROC_SEND_FLAGS 0
#endif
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

bool plat_find_program(const char *name, char *out, size_t cap) {
    (void)name;
    if (out != NULL && cap > 0) {
        out[0] = '\0';
    }
    return false;
}

ErrCode plat_run_filter(const char *const argv[], const PlatFilterRun *run, size_t *out_len) {
    (void)argv;
    (void)run;
    if (out_len != NULL) {
        *out_len = 0;
    }
    return ERR_UNAVAILABLE;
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
    char *const *args = (char *const *)argv;
    if (posix_spawnp(&pid, argv[0], NULL, NULL, args, environ) != 0) {
        return ERR_UNAVAILABLE;
    }
    out_child->pid = (int64_t)pid;
    return ERR_OK;
}

bool plat_child_reap(PlatChild *child) {
    if (child == NULL || child->pid <= 0) {
        return true;
    }
    if (waitpid((pid_t)child->pid, NULL, WNOHANG) != 0) {
        child->pid = 0;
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

static bool proc_is_program_in(const char *dir, size_t dir_len, const char *name, char *out, size_t cap) {
    if (dir_len == 0 || dir_len >= cap || dir[0] != '/') {
        return false;
    }
    int n = snprintf(out, cap, "%.*s/%s", (int)dir_len, dir, name);
    struct stat st = {0};
    return n > 0 && (size_t)n < cap && stat(out, &st) == 0 && S_ISREG(st.st_mode) && access(out, X_OK) == 0;
}

bool plat_find_program(const char *name, char *out, size_t cap) {
    static const char *const EXTRA_DIRS[] = {"/opt/homebrew/bin", "/usr/local/bin", "/home/linuxbrew/.linuxbrew/bin"};
    if (out == NULL || cap == 0) {
        return false;
    }
    out[0] = '\0';
    if (name == NULL || name[0] == '\0' || strchr(name, '/') != NULL) {
        return false;
    }
    const char *dir = getenv("PATH");
    while (dir != NULL && dir[0] != '\0') {
        size_t len = strcspn(dir, ":");
        if (proc_is_program_in(dir, len, name, out, cap)) {
            return true;
        }
        dir += len;
        dir += (dir[0] == ':') ? 1 : 0;
    }
    for (size_t i = 0; i < sizeof(EXTRA_DIRS) / sizeof(EXTRA_DIRS[0]); i++) {
        if (proc_is_program_in(EXTRA_DIRS[i], strlen(EXTRA_DIRS[i]), name, out, cap)) {
            return true;
        }
    }
    out[0] = '\0';
    return false;
}

static int64_t proc_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

static bool proc_open_channel(int fds[2]) {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
        return false;
    }
    bool is_ready = fcntl(fds[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(fds[1], F_SETFD, FD_CLOEXEC) == 0 &&
                    fcntl(fds[0], F_SETFL, O_NONBLOCK) == 0;
#if defined(SO_NOSIGPIPE)
    int on = 1;
    is_ready = is_ready && setsockopt(fds[0], SOL_SOCKET, SO_NOSIGPIPE, &on, (socklen_t)sizeof(on)) == 0;
#endif
    if (!is_ready) {
        close(fds[0]);
        close(fds[1]);
    }
    return is_ready;
}

static bool proc_spawn_on_channel(const char *const argv[], int child_fd, pid_t *out_pid) {
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attrs;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        return false;
    }
    if (posix_spawnattr_init(&attrs) != 0) {
        posix_spawn_file_actions_destroy(&actions);
        return false;
    }
    bool is_ready = posix_spawn_file_actions_adddup2(&actions, child_fd, STDIN_FILENO) == 0 &&
                    posix_spawn_file_actions_adddup2(&actions, child_fd, STDOUT_FILENO) == 0 &&
                    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) == 0;
#if defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
    is_ready = is_ready && posix_spawnattr_setflags(&attrs, POSIX_SPAWN_CLOEXEC_DEFAULT) == 0;
#endif
    char *const *args = (char *const *)argv;
    is_ready = is_ready && posix_spawnp(out_pid, argv[0], &actions, &attrs, args, environ) == 0;
    posix_spawnattr_destroy(&attrs);
    posix_spawn_file_actions_destroy(&actions);
    return is_ready;
}

static size_t proc_send_input(int fd, ByteSlice input, size_t sent) {
    ssize_t n = send(fd, &input.ptr[sent], input.len - sent, PROC_SEND_FLAGS);
    if (n >= 0) {
        sent += (size_t)n;
    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        sent = input.len;
    }
    if (sent == input.len) {
        (void)shutdown(fd, SHUT_WR);
    }
    return sent;
}

static bool proc_read_output(int fd, const PlatFilterRun *run, size_t *len) {
    char chunk[1024];
    ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
    if (n < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    }
    size_t room = run->out_cap - 1u - *len;
    size_t kept = ((size_t)n < room) ? (size_t)n : room;
    memcpy(&run->out[*len], chunk, kept);
    *len += kept;
    return n > 0;
}

static ErrCode proc_check_limits(const PlatFilterRun *run, int64_t deadline_ms) {
    if (run->should_cancel != NULL && atomic_load(run->should_cancel)) {
        return ERR_UNAVAILABLE;
    }
    return (proc_now_ms() >= deadline_ms) ? ERR_TIMEOUT : ERR_OK;
}

static ErrCode proc_exchange(int fd, const PlatFilterRun *run, int64_t deadline_ms, size_t *len) {
    size_t sent = 0;
    bool is_open = true;
    while (is_open) {
        ErrCode err = proc_check_limits(run, deadline_ms);
        if (err != ERR_OK) {
            return err;
        }
        bool has_input = sent < run->input.len;
        struct pollfd pfd = {.fd = fd, .events = has_input ? (short)(POLLIN | POLLOUT) : (short)POLLIN};
        if (poll(&pfd, 1, PROC_POLL_MS) <= 0) {
            continue;
        }
        if (has_input && (pfd.revents & (POLLOUT | POLLHUP | POLLERR)) != 0) {
            sent = proc_send_input(fd, run->input, sent);
        }
        if ((pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            is_open = proc_read_output(fd, run, len);
        }
    }
    return ERR_OK;
}

static ErrCode proc_finish(pid_t pid, const PlatFilterRun *run, int64_t deadline_ms, ErrCode err) {
    int status = 0;
    pid_t rc = 0;
    while (err == ERR_OK && rc == 0) {
        rc = waitpid(pid, &status, WNOHANG);
        if (rc == 0) {
            (void)poll(NULL, 0, 1);
            err = proc_check_limits(run, deadline_ms);
        }
    }
    if (err != ERR_OK && rc == 0) {
        (void)kill(pid, SIGKILL);
        (void)waitpid(pid, &status, 0);
        return err;
    }
    return (rc == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0) ? ERR_OK : ERR_IO;
}

ErrCode plat_run_filter(const char *const argv[], const PlatFilterRun *run, size_t *out_len) {
    if (argv == NULL || argv[0] == NULL || run == NULL || run->input.ptr == NULL || run->input.len == 0 ||
        run->out == NULL || run->out_cap == 0 || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    run->out[0] = '\0';
    *out_len = 0;
    int fds[2] = {-1, -1};
    if (!proc_open_channel(fds)) {
        return ERR_IO;
    }
    pid_t pid = 0;
    bool is_started = proc_spawn_on_channel(argv, fds[1], &pid);
    close(fds[1]);
    if (!is_started) {
        close(fds[0]);
        return ERR_UNAVAILABLE;
    }
    size_t len = 0;
    int64_t deadline_ms = proc_now_ms() + (int64_t)run->timeout_ms;
    ErrCode err = proc_exchange(fds[0], run, deadline_ms, &len);
    close(fds[0]);
    run->out[len] = '\0';
    *out_len = len;
    return proc_finish(pid, run, deadline_ms, err);
}

void plat_server_process_setup(void) {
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
