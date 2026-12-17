#include "cli.h"

#include <SDL3/SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/profile.h"
#include "crypto/crypto.h"
#include "platform/plat_fs.h"
#include "platform/plat_paths.h"
#include "platform/plat_url_scheme.h"
#include "ui/account_file.h"

#define CLI_DEFAULT_HOST "127.0.0.1"
#define CLI_DEFAULT_PORT 7200u

static void cli_print_usage(const char *program) {
    fprintf(stderr,
            "Usage:\n"
            "  %s [--name <user>] [--server <host:port>] [options]\n"
            "\n"
            "Without --name, Clack opens the last account that signed in, or its\n"
            "welcome screen (sign in, create an account, reset a password).\n"
            "\n"
            "  --name <user>        Account name on the hub: 1-32 of A-Z a-z 0-9 . _ -\n"
            "  --server <host:port> Hub address (default 127.0.0.1:7200; IPv6 as [::1]:7200)\n"
            "\n"
            "Options:\n"
            "  --channel <name>     Channel to open at startup (default general)\n"
            "  --db <path>          Local SQLite cache (requires --name; default: one file\n"
            "                       per account and server in the user data directory)\n"
            "  --data-dir <dir>     Use this directory instead of the user data directory\n"
            "                       (history files and the remembered account)\n"
            "  --tls                Connect with TLS 1.3 (the hub's key is still pinned)\n"
            "  --tls-ca <file.pem>  Trust only this CA for TLS (default: system roots)\n"
            "  --font <path.ttf>    Font to use instead of the system default\n"
            "  --screenshot <file>  Render ~1.5 s, save a BMP screenshot and exit\n"
            "  --bench-frames <n>   Profiling: redraw n frames non-stop, log timings, exit\n"
            "  --bench-startup      Measure cold-start to first interactive frame and exit\n"
            "  --bench-memory <s>   Log memory use s seconds after start and exit\n"
            "  --password-stdin     Read the password for --name from standard input (one\n"
            "                       line) and sign in with it when no session is saved\n"
            "  --no-keychain        Keep the session in memory only (ask for the password\n"
            "                       on every start) instead of the OS keychain\n"
            "  --forget-hub-key     Trust a new server identity key once (only after its\n"
            "                       operator confirms the server was reinstalled)\n"
            "  --open <clack://...> Open a message permalink in a workspace already set up\n"
            "                       here (a bare clack:// argument works too; never connects\n"
            "                       to a new hub)\n"
            "  --register-url-handler\n"
            "                       Make this program open clack:// links for this user\n"
            "                       (Windows registry / Linux .desktop file) and exit\n"
            "  --cache-max-mb <N>   Max disk media cache size in MiB (default 1024)\n"
            "  --help               Show this help\n",
            program);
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

static bool cli_copy_bounded(char *dst, size_t dst_cap, const char *src) {
    size_t len = strlen(src);
    if (len == 0 || len >= dst_cap) {
        return false;
    }
    memcpy(dst, src, len + 1);
    return true;
}

// Part 14A: a clack:// permalink to open at startup. A malformed one is
// ignored with a warning (the OS URL handler may pass anything); it never
// stops the app from starting and is validated again before use.
static void cli_take_link(const char *text, AppConfig *config) {
    Permalink link = {0};
    size_t len = strnlen(text, PERMALINK_MAX_URI_BYTES + 1u);
    if (len > PERMALINK_MAX_URI_BYTES || permalink_parse(str_make(text, len), &link) != ERR_OK) {
        fprintf(stderr, "ignoring an invalid clack:// link\n");
        return;
    }
    memcpy(config->open_link, text, len);
    config->open_link[len] = '\0';
}

// Applies one "--flag value" pair. Returns false on an invalid value.
static bool cli_apply_option(const char *flag, const char *value, AppConfig *config) {
    if (strcmp(flag, "--name") == 0) {
        return proto_user_name_is_valid(str_from_cstr(value)) &&
               cli_copy_bounded(config->user_name, sizeof(config->user_name), value);
    }
    if (strcmp(flag, "--server") == 0) {
        config->has_explicit_server = true;
        return account_endpoint_parse(str_from_cstr(value), config->server_host, &config->server_port);
    }
    if (strcmp(flag, "--channel") == 0) {
        return proto_channel_name_is_valid(str_from_cstr(value)) &&
               cli_copy_bounded(config->initial_channel, sizeof(config->initial_channel), value);
    }
    if (strcmp(flag, "--db") == 0) {
        config->has_explicit_db = true;
        return cli_copy_bounded(config->db_path, sizeof(config->db_path), value);
    }
    if (strcmp(flag, "--data-dir") == 0) {
        size_t len = strlen(value);
        // Stored with a trailing separator, like SDL_GetPrefPath's.
        if (len == 0 || len + 2 > sizeof(config->data_dir)) {
            return false;
        }
        bool has_slash = value[len - 1] == '/';
        snprintf(config->data_dir, sizeof(config->data_dir), "%s%s", value, has_slash ? "" : "/");
        return true;
    }
    if (strcmp(flag, "--tls-ca") == 0) {
        config->use_tls = true;
        return cli_copy_bounded(config->tls_ca_file, sizeof(config->tls_ca_file), value);
    }
    if (strcmp(flag, "--font") == 0) {
        config->font_path = value;
        return true;
    }
    if (strcmp(flag, "--bench-frames") == 0) {
        return cli_parse_count(value, &config->bench_frames);
    }
    if (strcmp(flag, "--bench-memory") == 0) {
        return cli_parse_count(value, &config->bench_memory_s) && config->bench_memory_s <= 3600u;
    }
    if (strcmp(flag, "--cache-max-mb") == 0) {
        uint32_t mb = 0;
        if (!cli_parse_count(value, &mb) || mb > 65536u) {
            return false;
        }
        config->cache_max_mb = mb;
        return true;
    }
    if (strcmp(flag, "--screenshot") == 0) {
        config->screenshot_path = value;
        return true;
    }
    if (strcmp(flag, "--open") == 0) {
        cli_take_link(value, config);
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
    if (strcmp(flag, "--bench-startup") == 0) {
        config->bench_startup = true;
        return true;
    }
    if (strcmp(flag, "--tls") == 0) {
        config->use_tls = true;
        return true;
    }
    if (strcmp(flag, "--password-stdin") == 0) {
        config->has_password_stdin_flag = true;
        return true;
    }
    return false;
}

// Part 22: one line from standard input, without its line ending. The
// buffer is wiped on every failure. Never echoes or logs the password.
static bool cli_read_stdin_password(AppConfig *config) {
    char line[PASSWORD_MAX_BYTES + 2] = {0};
    bool is_ok = fgets(line, (int)sizeof(line), stdin) != NULL;
    size_t len = is_ok ? strlen(line) : 0;
    while (len > 0 && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
        line[--len] = '\0';
    }
    is_ok = is_ok && password_is_valid(str_make(line, len));
    if (is_ok) {
        memcpy(config->stdin_password, line, len);
        config->stdin_password[len] = '\0';
        config->stdin_password_len = len;
    }
    crypto_wipe(line, sizeof(line));
    return is_ok;
}

// Part 17: how the OS launches us for a clicked clack:// link. Exactly one
// argument follows. A link that broke out of the registry's or .desktop
// file's quotes shows up as extra arguments, and is refused whole rather
// than letting it set --data-dir, --font, --server or any other option.
// With no link at all (an app-menu launch, where the .desktop %u expands to
// nothing) it starts normally with the default options.
static CliResult cli_parse_url_handler(int argc, char **argv, AppConfig *config) {
    if (argc == 2) {
        return CLI_RUN;
    }
    if (argc != 3 || !permalink_has_scheme(str_from_cstr(argv[2]))) {
        fprintf(stderr, "%s takes exactly one clack:// link\n", PLAT_URL_HANDLER_FLAG);
        return CLI_EXIT_ERROR;
    }
    cli_take_link(argv[2], config);
    return CLI_RUN;
}

static CliResult cli_register_url_handler(void) {
    ErrCode err = plat_url_scheme_register();
    if (err == ERR_OK) {
        fprintf(stderr, "clack:// links now open in this copy of Clack.\n");
        return CLI_EXIT_OK;
    }
    fprintf(stderr, "could not register the clack:// handler: %s%s\n", err_str(err),
            (err == ERR_UNAVAILABLE) ? " (on macOS the app bundle registers it)" : "");
    return CLI_EXIT_ERROR;
}

CliResult cli_parse(int argc, char **argv, AppConfig *out_config) {
    AppConfig config = {0};
    config.use_keychain = true;
    memcpy(config.server_host, CLI_DEFAULT_HOST, sizeof(CLI_DEFAULT_HOST));
    config.server_port = CLI_DEFAULT_PORT;
    const char *program = (argc > 0) ? argv[0] : "clack";
    if (argc >= 2 && strcmp(argv[1], PLAT_URL_HANDLER_FLAG) == 0) {
        CliResult result = cli_parse_url_handler(argc, argv, &config);
        *out_config = config;
        return result;
    }
    if (argc == 2 && strcmp(argv[1], "--register-url-handler") == 0) {
        return cli_register_url_handler();
    }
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
        if (permalink_has_scheme(str_from_cstr(argv[i]))) {
            cli_take_link(argv[i], &config);  // Linux .desktop "%u" passes the URI bare.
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
    if (config.has_password_stdin_flag) {
        if (config.user_name[0] == '\0' || !cli_read_stdin_password(&config)) {
            fprintf(stderr, "--password-stdin needs --name and one valid password line on standard input\n");
            return CLI_EXIT_ERROR;
        }
    }
    if (config.has_explicit_db && config.user_name[0] == '\0') {
        fprintf(stderr, "--db needs --name: a history file belongs to one account\n");
        cli_print_usage(program);
        return CLI_EXIT_ERROR;
    }
    *out_config = config;
    return CLI_RUN;
}

// No --name: the last account that signed in, unless --server names
// another hub. A missing or invalid file just means "no account yet".
static void cli_recall_account(AppConfig *config) {
    AccountRef ref = {0};
    ErrCode err = account_file_load(config->account_file_path, &ref);
    if (err != ERR_OK) {
        if (err != ERR_NOT_FOUND) {
            LOG_WARN("ignoring %s: %s", config->account_file_path, err_str(err));
        }
        return;
    }
    bool is_same_server = strcmp(ref.host, config->server_host) == 0 && ref.port == config->server_port;
    if (config->has_explicit_server && !is_same_server) {
        return;
    }
    memcpy(config->user_name, ref.user_name, sizeof(config->user_name));
    memcpy(config->server_host, ref.host, sizeof(config->server_host));
    config->server_port = ref.port;
}

// The per-user data directory (platform/plat_paths.h: the same place
// SDL_GetPrefPath("clack", "clack") used, on every OS). It holds the
// encrypted history databases and the remembered account, so it is made
// owner-only (0700) on macOS and Linux.
static ErrCode cli_resolve_data_dir(AppConfig *config) {
    if (config->data_dir[0] != '\0') {
        // --data-dir: created (with parents) if missing.
        if (!SDL_CreateDirectory(config->data_dir)) {
            LOG_ERROR("cannot create data directory %s: %s", config->data_dir, SDL_GetError());
            return ERR_IO;
        }
        plat_chmod_private_dir(config->data_dir);
        return ERR_OK;
    }
    ErrCode err = plat_user_dir(PLAT_DIR_DATA, "clack/clack", config->data_dir, sizeof(config->data_dir));
    if (err != ERR_OK) {
        LOG_ERROR("cannot find or create the user data directory: %s", err_str(err));
    }
    return err;
}

ErrCode cli_resolve_paths(AppConfig *config) {
    ErrCode err = cli_resolve_data_dir(config);
    if (err != ERR_OK) {
        return err;
    }
    int m = snprintf(config->account_file_path, sizeof(config->account_file_path), "%s%s", config->data_dir,
                     ACCOUNT_FILE_NAME);
    if (m <= 0 || (size_t)m >= sizeof(config->account_file_path)) {
        return ERR_BUFFER_TOO_SMALL;
    }
    if (config->user_name[0] == '\0') {
        cli_recall_account(config);
    }
    if (config->user_name[0] == '\0' || config->has_explicit_db) {
        return ERR_OK;
    }
    AccountRef ref = {0};
    memcpy(ref.user_name, config->user_name, sizeof(ref.user_name));
    memcpy(ref.host, config->server_host, sizeof(ref.host));
    ref.port = config->server_port;
    return account_db_path(config->data_dir, &ref, config->db_path, sizeof(config->db_path));
}
