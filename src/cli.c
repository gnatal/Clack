#include "cli.h"

#include <SDL3/SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLI_DEFAULT_HOST "127.0.0.1"
#define CLI_DEFAULT_PORT 7200u

static void cli_print_usage(const char *program) {
    fprintf(stderr,
            "Usage:\n"
            "  %s --name <user> [--server <host:port>] [options]\n"
            "\n"
            "  --name <user>        Account name on the hub: 1-32 of A-Z a-z 0-9 . _ -\n"
            "                       (sign in, or create the account, with a password)\n"
            "  --server <host:port> Hub address (default 127.0.0.1:7200)\n"
            "\n"
            "Options:\n"
            "  --channel <name>     Channel to open at startup (default general)\n"
            "  --db <path>          Local SQLite cache (default: one file per account and\n"
            "                       server in the user data directory)\n"
            "  --font <path.ttf>    Font to use instead of the system default\n"
            "  --screenshot <file>  Render ~1.5 s, save a BMP screenshot and exit\n"
            "  --bench-frames <n>   Profiling: redraw n frames non-stop, log timings, exit\n"
            "  --no-keychain        Keep the session in memory only (ask for the password\n"
            "                       on every start) instead of the OS keychain\n"
            "  --forget-hub-key     Trust a new server identity key once (only after its\n"
            "                       operator confirms the server was reinstalled)\n"
            "  --help               Show this help\n",
            program);
}

static bool cli_parse_port(const char *text, uint16_t *out_port) {
    errno = 0;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < 1 || value > 65535) {
        return false;
    }
    *out_port = (uint16_t)value;
    return true;
}

static bool cli_parse_count(const char *text, uint32_t *out_count) {
    errno = 0;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < 1 || value > 1000000) {
        return false;
    }
    *out_count = (uint32_t)value;
    return true;
}

// Hostnames and IPv4 literals only: letters, digits, '.' and '-'.
static bool cli_host_is_valid(const char *host, size_t len) {
    if (len == 0 || len > NET_MAX_HOST_BYTES) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = host[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     c == '.' || c == '-';
        if (!is_ok) {
            return false;
        }
    }
    return true;
}

static bool cli_parse_endpoint(const char *text, AppConfig *config) {
    const char *colon = strrchr(text, ':');
    if (colon == NULL) {
        return false;
    }
    size_t host_len = (size_t)(colon - text);
    if (!cli_host_is_valid(text, host_len) || !cli_parse_port(colon + 1, &config->server_port)) {
        return false;
    }
    memcpy(config->server_host, text, host_len);
    config->server_host[host_len] = '\0';
    return true;
}

static bool cli_copy_bounded(char *dst, size_t dst_cap, const char *src) {
    size_t len = strlen(src);
    if (len == 0 || len >= dst_cap) {
        return false;
    }
    memcpy(dst, src, len + 1);
    return true;
}

// Applies one "--flag value" pair. Returns false on an invalid value.
static bool cli_apply_option(const char *flag, const char *value, AppConfig *config) {
    if (strcmp(flag, "--name") == 0) {
        return proto_user_name_is_valid(str_from_cstr(value)) &&
               cli_copy_bounded(config->user_name, sizeof(config->user_name), value);
    }
    if (strcmp(flag, "--server") == 0) {
        return cli_parse_endpoint(value, config);
    }
    if (strcmp(flag, "--channel") == 0) {
        return proto_channel_name_is_valid(str_from_cstr(value)) &&
               cli_copy_bounded(config->initial_channel, sizeof(config->initial_channel), value);
    }
    if (strcmp(flag, "--db") == 0) {
        return cli_copy_bounded(config->db_path, sizeof(config->db_path), value);
    }
    if (strcmp(flag, "--font") == 0) {
        config->font_path = value;
        return true;
    }
    if (strcmp(flag, "--bench-frames") == 0) {
        return cli_parse_count(value, &config->bench_frames);
    }
    if (strcmp(flag, "--screenshot") == 0) {
        config->screenshot_path = value;
        return true;
    }
    fprintf(stderr, "unknown option: %s\n", flag);
    return false;
}

// Flags that take no value. Returns false when `flag` is not one of them.
static bool cli_apply_switch(const char *flag, AppConfig *config) {
    if (strcmp(flag, "--no-keychain") == 0) {
        config->use_keychain = false;
        return true;
    }
    if (strcmp(flag, "--forget-hub-key") == 0) {
        config->should_forget_hub_key = true;
        return true;
    }
    return false;
}

CliResult cli_parse(int argc, char **argv, AppConfig *out_config) {
    AppConfig config = {0};
    config.use_keychain = true;
    memcpy(config.server_host, CLI_DEFAULT_HOST, sizeof(CLI_DEFAULT_HOST));
    config.server_port = CLI_DEFAULT_PORT;
    const char *program = (argc > 0) ? argv[0] : "clack";
    // Options come in "--flag value" pairs, except the switches above.
    int i = 1;
    while (i < argc) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            cli_print_usage(program);
            return CLI_EXIT_OK;
        }
        if (cli_apply_switch(argv[i], &config)) {
            i += 1;
            continue;
        }
        if (i + 1 >= argc || !cli_apply_option(argv[i], argv[i + 1], &config)) {
            fprintf(stderr, "invalid or missing value for %s\n", argv[i]);
            cli_print_usage(program);
            return CLI_EXIT_ERROR;
        }
        i += 2;
    }
    if (config.user_name[0] == '\0') {
        fprintf(stderr, "--name is required\n");
        cli_print_usage(program);
        return CLI_EXIT_ERROR;
    }
    *out_config = config;
    return CLI_RUN;
}

ErrCode cli_resolve_db_path(AppConfig *config) {
    if (config->db_path[0] != '\0') {
        return ERR_OK;
    }
    char *dir = SDL_GetPrefPath("clack", "clack");
    if (dir == NULL) {
        return ERR_IO;
    }
    // One cache per (account, server): ids from different hubs must never mix.
    // Both parts were validated in cli_parse to [A-Za-z0-9._-], so they cannot
    // contain '/' and, behind the "clack-" prefix, cannot form "..".
    int n = snprintf(config->db_path, sizeof(config->db_path), "%sclack-%s@%s-%u.db", dir,
                     config->user_name, config->server_host, (unsigned)config->server_port);
    SDL_free(dir);
    if (n < 0 || (size_t)n >= sizeof(config->db_path)) {
        config->db_path[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    return ERR_OK;
}
