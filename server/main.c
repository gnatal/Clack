// clack_server: the Part 2 hub. Parses flags, runs the hub until SIGINT/SIGTERM.

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "hub.h"

#define DEFAULT_PORT       7200u
#define DEFAULT_DB_PATH    "clack-server.db"
#define DEFAULT_BLOB_DIR   "clack-server-blobs"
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
            "  --port <n>           TCP port (default %u; 0 = any free port)\n"
            "  --db <path>          Server database (default %s)\n"
            "  --blob-dir <path>    Attachment storage directory (default %s)\n"
            "  --local              Listen on 127.0.0.1 only\n"
            "  --rate-burst <n>     Per-user burst of posts/invites/creates (default %u)\n"
            "  --rate-per-sec <n>   Per-user sustained rate (default %u)\n"
            "  --register-burst <n> Hub-wide burst of new accounts (default 10)\n"
            "  --register-per-sec <n> Hub-wide sustained new accounts per second (default 2)\n"
            "  --help               Show this help\n",
            program, DEFAULT_PORT, DEFAULT_DB_PATH, DEFAULT_BLOB_DIR, DEFAULT_RATE_BURST,
            DEFAULT_RATE_PER_S);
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

// Returns 0 to run, 1 to exit successfully (--help), 2 on bad arguments.
static int server_parse_args(int argc, char **argv, HubConfig *config) {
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

int main(int argc, char **argv) {
    HubConfig config = {0};
    config.port = DEFAULT_PORT;
    config.db_path = DEFAULT_DB_PATH;
    config.blob_dir = DEFAULT_BLOB_DIR;
    config.user_rate.burst = DEFAULT_RATE_BURST;
    config.user_rate.per_second = DEFAULT_RATE_PER_S;
    int parse = server_parse_args(argc, argv, &config);
    if (parse != 0) {
        return (parse == 1) ? EXIT_SUCCESS : 2;
    }
    if (crypto_init() != ERR_OK) {
        LOG_ERROR("libsodium initialisation failed");
        return EXIT_FAILURE;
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
