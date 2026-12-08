// clack_server: the Part 2 hub. Parses flags, runs the hub until SIGINT/SIGTERM.

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub.h"
#include "net/protocol.h"

#define DEFAULT_PORT       7200u
#define DEFAULT_DB_PATH    "clack-server.db"
#define DEFAULT_BLOB_DIR   "clack-server-blobs"
#define DEFAULT_SEG_DIR    "clack-server-segments"
#define DEFAULT_RATE_BURST 20u
#define DEFAULT_RATE_PER_S 5u

// Set once before signals are installed; read by the handler only.
static Hub *g_hub = NULL;

static void server_on_signal(int signo) {
    (void)signo;
    if (g_hub != NULL) {
        hub_request_stop(g_hub);  // Async-signal-safe.
    }
}

static void server_print_usage(const char *program) {
    fprintf(stderr,
            "Usage: %s [options]\n"
            "\n"
            "Options:\n"
            "  --port <n>             TCP port (default %u; 0 = any free port)\n"
            "  --db <path>            Server database (default %s)\n"
            "  --blob-dir <path>      Attachment storage directory (default %s)\n"
            "  --seg-dir <path>       Append-only segment log directory (default %s)\n"
            "  --max-seg-bytes <n>    Segment rotation threshold in bytes (default 16 MiB)\n"
            "  --user-byte-quota <n>  Per-user storage quota in bytes (default 100 MiB)\n"
            "  --local                Listen on 127.0.0.1 only\n"
            "  --rate-burst <n>       Per-user burst of posts/invites/creates (default %u)\n"
            "  --rate-per-sec <n>     Per-user sustained rate (default %u)\n"
            "  --register-burst <n>   Hub-wide burst of new accounts (default 10)\n"
            "  --register-per-sec <n> Hub-wide sustained new accounts per second (default 2)\n"
            "  --reset-code <name>    Print a one-time password reset code for <name> (valid\n"
            "                         1 hour; works while the hub runs) and exit\n"
            "  --help                 Show this help\n",
            program, DEFAULT_PORT, DEFAULT_DB_PATH, DEFAULT_BLOB_DIR, DEFAULT_SEG_DIR,
            DEFAULT_RATE_BURST, DEFAULT_RATE_PER_S);
}

static bool server_parse_u32(const char *text, uint32_t min, uint32_t max, uint32_t *out) {
    errno = 0;
    char *end = NULL;
    long long value = strtoll(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < (long long)min ||
        value > (long long)max) {
        return false;
    }
    *out = (uint32_t)value;
    return true;
}

static bool server_parse_u64(const char *text, uint64_t min, uint64_t max, uint64_t *out) {
    if (text == NULL || text[0] == '\0' || text[0] == '-') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long value = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < min || value > max) {
        return false;
    }
    *out = (uint64_t)value;
    return true;
}

static bool server_apply_option(const char *flag, const char *value, HubConfig *config) {
    uint32_t number = 0;
    if (strcmp(flag, "--port") == 0 && server_parse_u32(value, 0, 65535, &number)) {
        config->port = (uint16_t)number;
        return true;
    }
    if (strcmp(flag, "--db") == 0 && value[0] != '\0') {
        config->db_path = value;
        return true;
    }
    if (strcmp(flag, "--blob-dir") == 0 && value[0] != '\0') {
        config->blob_dir = value;
        return true;
    }
    if (strcmp(flag, "--seg-dir") == 0 && value[0] != '\0') {
        config->seg_dir = value;
        return true;
    }
    if (strcmp(flag, "--max-seg-bytes") == 0) {
        return server_parse_u64(value, 4096u, 1024ull * 1024ull * 1024ull,
                                &config->max_segment_bytes);
    }
    if (strcmp(flag, "--user-byte-quota") == 0) {
        return server_parse_u64(value, 1u, UINT64_MAX / 2u, &config->user_byte_quota);
    }
    if (strcmp(flag, "--rate-burst") == 0) {
        return server_parse_u32(value, 1, 1000000, &config->user_rate.burst);
    }
    if (strcmp(flag, "--rate-per-sec") == 0) {
        return server_parse_u32(value, 1, 1000000, &config->user_rate.per_second);
    }
    if (strcmp(flag, "--register-burst") == 0) {
        return server_parse_u32(value, 1, 1000000, &config->register_rate.burst);
    }
    if (strcmp(flag, "--register-per-sec") == 0) {
        return server_parse_u32(value, 1, 1000000, &config->register_rate.per_second);
    }
    return false;
}

// --reset-code: the operator hands this code to the person (out of band);
// they enter it in Clack's "Forgot password?" screen with a new password.
static int server_issue_reset_code(const HubConfig *config, const char *user_name) {
    char code[RESET_CODE_CHARS + 1];
    ErrCode err = hub_issue_reset_code(config->db_path, str_from_cstr(user_name), code);
    if (err == ERR_NOT_FOUND) {
        fprintf(stderr, "no account named '%s' in %s\n", user_name, config->db_path);
        return EXIT_FAILURE;
    }
    if (err != ERR_OK) {
        fprintf(stderr, "could not issue a reset code: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    // Printed in groups so it can be read out loud or typed back easily.
    printf("Password reset code for %s (valid for 1 hour, works once):\n\n    ", user_name);
    for (size_t i = 0; i < RESET_CODE_CHARS; i++) {
        if (i > 0 && i % RESET_CODE_GROUP == 0) {
            putchar('-');
        }
        putchar(code[i]);
    }
    printf("\n\nIssuing another code replaces this one. Using it signs the account out everywhere.\n");
    crypto_wipe(code, sizeof(code));
    return EXIT_SUCCESS;
}

// Returns 0 to run, 1 to exit successfully (--help), 2 on bad arguments.
static int server_parse_args(int argc, char **argv, HubConfig *config, const char **out_reset_name) {
    const char *program = (argc > 0) ? argv[0] : "clack_server";
    int i = 1;
    while (i < argc) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            server_print_usage(program);
            return 1;
        }
        if (strcmp(argv[i], "--local") == 0) {
            config->is_loopback_only = true;
            i++;
            continue;
        }
        if (strcmp(argv[i], "--reset-code") == 0 && i + 1 < argc &&
            proto_user_name_is_valid(str_from_cstr(argv[i + 1]))) {
            *out_reset_name = argv[i + 1];
            i += 2;
            continue;
        }
        if (i + 1 >= argc || !server_apply_option(argv[i], argv[i + 1], config)) {
            fprintf(stderr, "invalid or missing value for %s\n", argv[i]);
            server_print_usage(program);
            return 2;
        }
        i += 2;
    }
    return 0;
}

static void server_install_signals(void) {
    struct sigaction action = {0};
    action.sa_handler = server_on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    // A client vanishing mid-write must not kill the server.
    signal(SIGPIPE, SIG_IGN);
}

static void server_raise_nofile(void) {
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

int main(int argc, char **argv) {
    server_raise_nofile();
    HubConfig config = {0};
    config.port = DEFAULT_PORT;
    config.db_path = DEFAULT_DB_PATH;
    config.blob_dir = DEFAULT_BLOB_DIR;
    config.seg_dir = DEFAULT_SEG_DIR;
    config.user_rate.burst = DEFAULT_RATE_BURST;
    config.user_rate.per_second = DEFAULT_RATE_PER_S;
    const char *reset_name = NULL;
    int parse = server_parse_args(argc, argv, &config, &reset_name);
    if (parse != 0) {
        return (parse == 1) ? EXIT_SUCCESS : 2;
    }
    if (crypto_init() != ERR_OK) {
        LOG_ERROR("libsodium initialisation failed");
        return EXIT_FAILURE;
    }
    if (reset_name != NULL) {
        return server_issue_reset_code(&config, reset_name);
    }
    Hub *hub = NULL;
    ErrCode err = hub_create(&config, &hub);
    if (err != ERR_OK) {
        LOG_ERROR("could not start the hub: %s", err_str(err));
        return EXIT_FAILURE;
    }
    g_hub = hub;
    server_install_signals();
    err = hub_run(hub);
    LOG_INFO("hub stopping");
    // Restore default handlers before freeing what the handler points at.
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    hub_destroy(&hub);
    return (err == ERR_OK) ? EXIT_SUCCESS : EXIT_FAILURE;
}
