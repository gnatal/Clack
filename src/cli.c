#include "cli.h"

#include <SDL3/SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void cli_print_usage(const char *program) {
    fprintf(stderr,
            "Usage:\n"
            "  %s --name <display name> --listen <port>       [options]\n"
            "  %s --name <display name> --connect <host:port> [options]\n"
            "\n"
            "Options:\n"
            "  --db <path>          SQLite history file (default: per-name file in the\n"
            "                       user data directory)\n"
            "  --font <path.ttf>    Font to use instead of the system default\n"
            "  --screenshot <file>  Render ~1.5 s, save a BMP screenshot and exit\n"
            "  --bench-frames <n>   Profiling: redraw n frames non-stop, log timings, exit\n"
            "  --help               Show this help\n",
            program, program);
}

static bool cli_parse_port(const char *text, bool allow_zero, uint16_t *out_port) {
    errno = 0;
    char *end = NULL;
    long value = strtol(text, &end, 10);
    long min = allow_zero ? 0 : 1;
    if (errno != 0 || end == text || *end != '\0' || value < min || value > 65535) {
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
    if (!cli_host_is_valid(text, host_len) || !cli_parse_port(colon + 1, false, &config->port)) {
        return false;
    }
    memcpy(config->remote_host, text, host_len);
    config->remote_host[host_len] = '\0';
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
static bool cli_apply_option(const char *flag, const char *value, AppConfig *config,
                             bool *has_mode) {
    if (strcmp(flag, "--name") == 0) {
        return proto_name_is_valid(str_from_cstr(value)) &&
               cli_copy_bounded(config->local_name, sizeof(config->local_name), value);
    }
    if (strcmp(flag, "--listen") == 0) {
        config->is_listener = true;
        *has_mode = true;
        return cli_parse_port(value, true, &config->port);
    }
    if (strcmp(flag, "--connect") == 0) {
        config->is_listener = false;
        *has_mode = true;
        return cli_parse_endpoint(value, config);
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

CliResult cli_parse(int argc, char **argv, AppConfig *out_config) {
    AppConfig config = {0};
    bool has_mode = false;
    const char *program = (argc > 0) ? argv[0] : "clack";
    // Options come in "--flag value" pairs.
    int i = 1;
    while (i < argc) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            cli_print_usage(program);
            return CLI_EXIT_OK;
        }
        if (i + 1 >= argc || !cli_apply_option(argv[i], argv[i + 1], &config, &has_mode)) {
            fprintf(stderr, "invalid or missing value for %s\n", argv[i]);
            cli_print_usage(program);
            return CLI_EXIT_ERROR;
        }
        i += 2;
    }
    if (config.local_name[0] == '\0' || !has_mode) {
        fprintf(stderr, "--name and one of --listen/--connect are required\n");
        cli_print_usage(program);
        return CLI_EXIT_ERROR;
    }
    *out_config = config;
    return CLI_RUN;
}

static bool cli_name_is_filename_safe(const char *name) {
    for (const char *p = name; *p != '\0'; p++) {
        char c = *p;
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     c == '-' || c == '_';
        if (!is_ok) {
            return false;
        }
    }
    return true;
}

ErrCode cli_resolve_db_path(AppConfig *config) {
    if (config->db_path[0] != '\0') {
        return ERR_OK;
    }
    char *dir = SDL_GetPrefPath("clack", "clack");
    if (dir == NULL) {
        return ERR_IO;
    }
    // The display name only becomes part of a path if it cannot escape the
    // directory (no '/', '..', or other special characters).
    const char *suffix = cli_name_is_filename_safe(config->local_name) ? config->local_name : "default";
    int n = snprintf(config->db_path, sizeof(config->db_path), "%shistory-%s.db", dir, suffix);
    SDL_free(dir);
    if (n < 0 || (size_t)n >= sizeof(config->db_path)) {
        config->db_path[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    return ERR_OK;
}
