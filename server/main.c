// clack_server: the hub. Loads the configuration (flags > CLACK_* env >
// --config TOML > defaults), runs the hub until SIGINT/SIGTERM, reloads live
// settings on SIGHUP, and offers a few operator subcommands.

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "core/log.h"
#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "hub.h"
#include "net/protocol.h"
#include "platform/plat_proc.h"

typedef enum {
    SERVER_RUN,
    SERVER_HELP,
    SERVER_VERSION,
    SERVER_RESET_CODE,
    SERVER_CREATE_INVITE,
    SERVER_REVOKE_INVITE,
    SERVER_LIST_INVITES,
    SERVER_BACKUP,
    SERVER_VERIFY_BACKUP,
    // Part 21.
    SERVER_SET_ROLE,
    SERVER_AUDIT_JSONL,
    SERVER_VERIFY_AUDIT,
    SERVER_EXPORT,
    SERVER_VERIFY_EXPORT,
    SERVER_SCIM_TOKEN,
} ServerCommand;

typedef struct {
    ServerCommand command;
    const char *argument;      // Name, code or directory for the command.
    const char *expires;       // --expires (create-invite)
    const char *max_uses;      // --max-uses (create-invite)
    const char *role;          // --role (set-role)
    const char *export_user;   // --export-user (export)
    ServerConfigSource source; // Settings flags only.
} ServerArgs;

// Set once before signals are installed; read by the handler only.
static Hub *g_hub = NULL;

static void server_on_signal(int signo) {
    if (g_hub == NULL) {
        return;
    }
#if defined(SIGHUP)
    if (signo == SIGHUP) {
        hub_request_reload(g_hub);  // Async-signal-safe.
        return;
    }
#else
    (void)signo;
#endif
    hub_request_stop(g_hub);  // Async-signal-safe.
}

static void server_print_usage(const char *program) {
    fprintf(stderr,
            "Usage: %s [--config <file.toml>] [settings...]\n"
            "       %s [--config <file>] <command>\n"
            "\n"
            "Commands (safe while the hub runs):\n"
            "  --create-invite [--expires 24h|7d|never] [--max-uses 1|10|unlimited]\n"
            "                         Print a new invite code (defaults: 7d, 1 use)\n"
            "  --revoke-invite <code> Revoke an invite\n"
            "  --list-invites         List invites (never their codes)\n"
            "  --reset-code <name>    Print a one-time password reset code (1 hour)\n"
            "  --backup <dir>         Consistent backup of database, blobs, segments\n"
            "  --verify-backup <dir>  Check a backup against its MANIFEST\n"
            "  --set-role <name> --role member|admin|owner\n"
            "                         Change an account's role (audit-logged)\n"
            "  --audit-jsonl <file|-> Verify the audit hash chain, then write it as JSON Lines\n"
            "  --verify-audit         Verify the audit hash chain only\n"
            "  --verify-export <zip>  Check an export archive against its manifest\n"
            "  --scim-token           Print a new SCIM bearer token and the hash for [scim] token_hash\n"
            "\n"
            "Commands (stop the hub first):\n"
            "  --export <file.zip> [--export-user <name>]\n"
            "                         Slack-compatible JSON export (E2EE content stays encrypted)\n"
            "  --version | --help\n"
            "\n"
            "Signals: SIGHUP reloads rate limits, registration and the TLS certificate.\n\n",
            program, program);
    server_config_print_help(stderr);
}

static void server_print_code(const char *code) {
    for (size_t i = 0; i < PROTO_INVITE_CODE_CHARS; i++) {
        if (i > 0 && i % RESET_CODE_GROUP == 0) {
            putchar('-');
        }
        putchar(code[i]);
    }
}

// ===========================================================================
// Arguments
// ===========================================================================

typedef struct {
    const char *flag;
    ServerCommand command;
    bool has_argument;
} CommandFlag;

static const CommandFlag COMMAND_FLAGS[] = {
    {"--help", SERVER_HELP, false},
    {"-h", SERVER_HELP, false},
    {"--version", SERVER_VERSION, false},
    {"--reset-code", SERVER_RESET_CODE, true},
    {"--create-invite", SERVER_CREATE_INVITE, false},
    {"--revoke-invite", SERVER_REVOKE_INVITE, true},
    {"--list-invites", SERVER_LIST_INVITES, false},
    {"--backup", SERVER_BACKUP, true},
    {"--verify-backup", SERVER_VERIFY_BACKUP, true},
    {"--set-role", SERVER_SET_ROLE, true},
    {"--audit-jsonl", SERVER_AUDIT_JSONL, true},
    {"--verify-audit", SERVER_VERIFY_AUDIT, false},
    {"--export", SERVER_EXPORT, true},
    {"--verify-export", SERVER_VERIFY_EXPORT, true},
    {"--scim-token", SERVER_SCIM_TOKEN, false},
};

// Returns how many argv entries were consumed (0 = not a command flag, -1 =
// bad usage).
static int server_take_command(ServerArgs *args, int argc, char **argv, int i) {
    for (size_t k = 0; k < sizeof(COMMAND_FLAGS) / sizeof(COMMAND_FLAGS[0]); k++) {
        const CommandFlag *c = &COMMAND_FLAGS[k];
        if (strcmp(argv[i], c->flag) != 0) {
            continue;
        }
        if (args->command != SERVER_RUN || (c->has_argument && i + 1 >= argc)) {
            return -1;  // Two commands, or a missing argument.
        }
        args->command = c->command;
        args->argument = c->has_argument ? argv[i + 1] : NULL;
        return c->has_argument ? 2 : 1;
    }
    const char **slot = NULL;
    if (strcmp(argv[i], "--config") == 0) {
        slot = &args->source.toml_path;
    } else if (strcmp(argv[i], "--expires") == 0) {
        slot = &args->expires;
    } else if (strcmp(argv[i], "--max-uses") == 0) {
        slot = &args->max_uses;
    } else if (strcmp(argv[i], "--role") == 0) {
        slot = &args->role;
    } else if (strcmp(argv[i], "--export-user") == 0) {
        slot = &args->export_user;
    }
    if (slot == NULL) {
        return 0;
    }
    if (i + 1 >= argc || *slot != NULL) {
        return -1;
    }
    *slot = argv[i + 1];
    return 2;
}

// Splits argv into the command and the settings flags (copied into
// `settings`, which has argc slots and lives as long as the process).
static bool server_parse_args(int argc, char **argv, char **settings, ServerArgs *out) {
    ServerArgs args = {0};
    args.command = SERVER_RUN;
    args.source.argv = settings;
    int i = 1;
    while (i < argc) {
        int used = server_take_command(&args, argc, argv, i);
        if (used < 0) {
            fprintf(stderr, "invalid use of %s\n", argv[i]);
            return false;
        }
        if (used > 0) {
            i += used;
            continue;
        }
        // A settings flag and (unless it is a switch) its value.
        int n = server_config_flag_is_switch(argv[i]) ? 1 : 2;
        for (int k = 0; k < n && i + k < argc; k++) {
            settings[args.source.argc] = argv[i + k];
            args.source.argc++;
        }
        i += n;
    }
    bool has_invite_options = args.expires != NULL || args.max_uses != NULL;
    if (has_invite_options && args.command != SERVER_CREATE_INVITE) {
        fprintf(stderr, "--expires and --max-uses go with --create-invite\n");
        return false;
    }
    if ((args.role != NULL) != (args.command == SERVER_SET_ROLE) ||
        (args.export_user != NULL && args.command != SERVER_EXPORT)) {
        fprintf(stderr, "--set-role needs --role; --export-user goes with --export\n");
        return false;
    }
    if (args.source.toml_path == NULL) {
        args.source.toml_path = getenv("CLACK_CONFIG");
    }
    *out = args;
    return true;
}

// ===========================================================================
// Commands
// ===========================================================================

static int server_reset_code(const ServerConfig *config, const char *user_name) {
    if (!proto_user_name_is_valid(str_from_cstr(user_name))) {
        fprintf(stderr, "not a valid user name\n");
        return 2;
    }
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
    printf("Password reset code for %s (valid for 1 hour, works once):\n\n    ", user_name);
    server_print_code(code);
    printf("\n\nIssuing another code replaces this one. Using it signs the account out everywhere.\n");
    crypto_wipe(code, sizeof(code));
    return EXIT_SUCCESS;
}

static int server_create_invite(const ServerConfig *config, const ServerArgs *args) {
    uint64_t expires_ms = 7ull * 86400ull * 1000ull;
    uint32_t max_uses = 1;
    bool is_valid = (args->expires == NULL ||
                     server_config_parse_duration_ms(str_from_cstr(args->expires), &expires_ms)) &&
                    (args->max_uses == NULL || server_config_parse_max_uses(str_from_cstr(args->max_uses), &max_uses));
    if (!is_valid) {
        fprintf(stderr, "--expires takes e.g. 24h, 7d or never; --max-uses 1..%u or unlimited\n",
                PROTO_MAX_INVITE_USES);
        return 2;
    }
    char code[PROTO_INVITE_CODE_CHARS + 1];
    uint64_t id = 0;
    ErrCode err = hub_create_invite(config->db_path, expires_ms, max_uses, code, &id);
    if (err != ERR_OK) {
        fprintf(stderr, "could not create an invite: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    printf("Invite %llu (%s, %s). Shown once; only its hash is stored:\n\n    ", (unsigned long long)id,
           (expires_ms == 0) ? "never expires" : (args->expires != NULL ? args->expires : "expires in 7d"),
           (max_uses == 0) ? "unlimited uses" : (max_uses == 1 ? "1 use" : "limited uses"));
    server_print_code(code);
    printf("\n\nShare as: clack://invite/<host>:%u/", config->port);
    server_print_code(code);
    printf("%s\n", config->live.tls_cert_path[0] != '\0' ? "?tls=1" : "");
    crypto_wipe(code, sizeof(code));
    return EXIT_SUCCESS;
}

static int server_revoke_invite(const ServerConfig *config, const char *code) {
    ErrCode err = hub_revoke_invite(config->db_path, str_from_cstr(code));
    if (err == ERR_INVALID_ARG || err == ERR_NOT_FOUND) {
        fprintf(stderr, "no invite has that code\n");
        return EXIT_FAILURE;
    }
    if (err != ERR_OK) {
        fprintf(stderr, "could not revoke the invite: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    printf("Invite revoked.\n");
    return EXIT_SUCCESS;
}

static void server_print_invite(const HubInviteInfo *inv, void *userdata) {
    (void)userdata;
    char uses[24];
    if (inv->max_uses == 0) {
        snprintf(uses, sizeof(uses), "%u/unlimited", inv->uses_count);
    } else {
        snprintf(uses, sizeof(uses), "%u/%u", inv->uses_count, inv->max_uses);
    }
    const char *state = inv->is_revoked ? "revoked" : (inv->is_usable ? "active" : "expired/used");
    printf("%6llu  %-12s %-16s created %lld  expires %lld  by %llu\n", (unsigned long long)inv->id, state, uses,
           (long long)(inv->created_at_ms / 1000), (long long)(inv->expires_at_ms / 1000),
           (unsigned long long)inv->creator_id);
}

static int server_list_invites(const ServerConfig *config) {
    printf("    id  state        uses             (unix seconds; expires 0 = never; by 0 = operator)\n");
    ErrCode err = hub_list_invites(config->db_path, server_print_invite, NULL);
    if (err != ERR_OK) {
        fprintf(stderr, "could not list invites: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

static void server_print_report(const char *verb, const HubBackupReport *r) {
    printf("%s: database %llu bytes, %u blobs (%llu bytes), %u segments (%llu bytes)\n", verb,
           (unsigned long long)r->db_bytes, r->blob_files, (unsigned long long)r->blob_bytes, r->segment_files,
           (unsigned long long)r->segment_bytes);
}

static int server_backup(const ServerConfig *config, const char *dir, bool is_verify_only) {
    HubBackupReport report = {0};
    ErrCode err = is_verify_only ? hub_verify_backup(dir, &report)
                                 : hub_backup(config->db_path, config->blob_dir, config->seg_dir, dir, &report);
    if (err != ERR_OK) {
        fprintf(stderr, "%s failed: %s\n", is_verify_only ? "verification" : "backup", err_str(err));
        return EXIT_FAILURE;
    }
    server_print_report(is_verify_only ? "Verified" : "Backed up and verified", &report);
    return EXIT_SUCCESS;
}

// ===========================================================================
// Running the hub
// ===========================================================================

#if defined(_WIN32)
#include <windows.h>

// Part 20: Windows live-reload mechanism (equivalent to POSIX SIGHUP).
// A named event ("Local\\ClackServerReload") wakes a tiny waiter thread that
// calls hub_request_reload(g_hub). Operators run `clack_server --reload`.
static HANDLE g_win_reload_event = NULL;
static HANDLE g_win_stop_event = NULL;
static HANDLE g_win_reload_thread = NULL;

static DWORD WINAPI server_win_reload_loop(LPVOID param) {
    (void)param;
    HANDLE handles[2] = {g_win_stop_event, g_win_reload_event};
    for (;;) {
        DWORD rc = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (rc == WAIT_OBJECT_0 + 1u) {
            if (g_hub != NULL) {
                hub_request_reload(g_hub);
            }
            continue;
        }
        break;
    }
    return 0;
}

static void server_install_signals(void) {
    signal(SIGINT, server_on_signal);
    signal(SIGTERM, server_on_signal);
    g_win_stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_win_reload_event = CreateEventW(NULL, FALSE, FALSE, L"Local\\ClackServerReload");
    if (g_win_stop_event != NULL && g_win_reload_event != NULL) {
        g_win_reload_thread = CreateThread(NULL, 0, server_win_reload_loop, NULL, 0, NULL);
    }
}

static void server_restore_signals(void) {
    if (g_win_stop_event != NULL) {
        SetEvent(g_win_stop_event);
    }
    if (g_win_reload_thread != NULL) {
        WaitForSingleObject(g_win_reload_thread, 2000);
        CloseHandle(g_win_reload_thread);
        g_win_reload_thread = NULL;
    }
    if (g_win_reload_event != NULL) {
        CloseHandle(g_win_reload_event);
        g_win_reload_event = NULL;
    }
    if (g_win_stop_event != NULL) {
        CloseHandle(g_win_stop_event);
        g_win_stop_event = NULL;
    }
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
}
#else
static void server_install_signals(void) {
    struct sigaction action = {0};
    action.sa_handler = server_on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
}

static void server_restore_signals(void) {
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    signal(SIGHUP, SIG_DFL);
}
#endif

static void server_announce(Hub *hub, const ServerConfig *config) {
    char fp[AUTH_FINGERPRINT_CHARS];
    hub_identity_fingerprint(hub, fp);
    LOG_INFO("clack_server %s listening on port %u (%s, registration %s)", CLACK_SERVER_VERSION, hub_port(hub),
             hub_uses_tls(hub) ? "TLS 1.3" : "no TLS", server_config_registration_name(config->live.registration));
    LOG_INFO("hub identity fingerprint: %.*s", (int)AUTH_FINGERPRINT_CHARS, fp);
    // Part 16: the public key federation peers pin ([federation] peers).
    uint8_t key[AUTH_IDENTITY_PUBLIC_BYTES];
    hub_identity_public(hub, key);
    char key_hex[2u * AUTH_IDENTITY_PUBLIC_BYTES + 1u];
    for (size_t i = 0; i < AUTH_IDENTITY_PUBLIC_BYTES; i++) {
        snprintf(&key_hex[2u * i], 3, "%02x", (unsigned)key[i]);
    }
    LOG_INFO("hub identity key (for federation peers): %s", key_hex);
    if (config->fed_peer_count > 0) {
        LOG_INFO("federation: %u peer(s) as '%s'", (unsigned)config->fed_peer_count, config->fed_label);
    }
    if (hub_admin_port(hub) != 0) {
        LOG_INFO("admin listener (healthz, metrics) on port %u", hub_admin_port(hub));
    }
    char code[PROTO_INVITE_CODE_CHARS + 1];
    bool is_created = false;
    if (hub_bootstrap_invite(hub, code, &is_created) == ERR_OK && is_created) {
        // Printed (not logged) once, so the first admin can join.
        printf("\nNo accounts yet. First invite (1 use, valid 7 days, shown only now):\n\n    ");
        server_print_code(code);
        printf("\n\nRevoke it with --revoke-invite if it leaks.\n\n");
        fflush(stdout);
        crypto_wipe(code, sizeof(code));
    }
}

// ===========================================================================
// Part 21 commands
// ===========================================================================

static bool server_parse_role(const char *text, ProtoRole *out) {
    if (strcmp(text, "member") == 0) {
        *out = PROTO_ROLE_MEMBER;
    } else if (strcmp(text, "admin") == 0) {
        *out = PROTO_ROLE_ADMIN;
    } else if (strcmp(text, "owner") == 0) {
        *out = PROTO_ROLE_OWNER;
    } else {
        return false;
    }
    return true;
}

static int server_set_role(const ServerConfig *config, const ServerArgs *args) {
    ProtoRole role = PROTO_ROLE_MEMBER;
    if (!server_parse_role(args->role, &role) || !proto_user_name_is_valid(str_from_cstr(args->argument))) {
        fprintf(stderr, "usage: --set-role <name> --role member|admin|owner\n");
        return 2;
    }
    ErrCode err = hub_set_role_offline(config->db_path, str_from_cstr(args->argument), role);
    if (err == ERR_NOT_FOUND) {
        fprintf(stderr, "no account named '%s' in %s\n", args->argument, config->db_path);
        return EXIT_FAILURE;
    }
    if (err != ERR_OK) {
        fprintf(stderr, "could not change the role: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    printf("%s is now %s. Connected clients see it after their next sign-in; admin requests use it at once.\n",
           args->argument, args->role);
    return EXIT_SUCCESS;
}

static int server_audit(const ServerConfig *config, const char *out_path) {
    bool is_stdout = out_path != NULL && strcmp(out_path, "-") == 0;
    FILE *out = NULL;
    if (out_path != NULL) {
        out = is_stdout ? stdout : fopen(out_path, "wb");
        if (out == NULL) {
            fprintf(stderr, "cannot write %s\n", out_path);
            return EXIT_FAILURE;
        }
    }
    uint64_t entries = 0;
    ErrCode err = hub_audit_export(config->db_path, out, &entries);
    if (out != NULL && !is_stdout && fclose(out) != 0 && err == ERR_OK) {
        err = ERR_IO;
    }
    if (err == ERR_INTEGRITY) {
        fprintf(stderr, "AUDIT LOG TAMPERED: the hash chain does not verify (see the log for the entry)\n");
        return EXIT_FAILURE;
    }
    if (err != ERR_OK) {
        fprintf(stderr, "audit log: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    fprintf(stderr, "audit log intact: %llu entries\n", (unsigned long long)entries);
    return EXIT_SUCCESS;
}

static int server_export(const ServerConfig *config, const ServerArgs *args) {
    uint64_t messages = 0;
    uint64_t bytes = 0;
    ErrCode err = hub_export_offline(config->db_path, config->seg_dir, args->export_user, args->argument, &messages,
                                     &bytes);
    if (err != ERR_OK) {
        fprintf(stderr, "export failed: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    printf("Exported %llu messages to %s (%llu bytes).\n", (unsigned long long)messages, args->argument,
           (unsigned long long)bytes);
    return EXIT_SUCCESS;
}

static int server_verify_export(const char *path) {
    uint64_t messages = 0;
    uint32_t files = 0;
    ErrCode err = hub_export_verify_file(path, &messages, &files);
    if (err != ERR_OK) {
        fprintf(stderr, "export does NOT verify: %s\n", err_str(err));
        return EXIT_FAILURE;
    }
    printf("Export intact: %u files, %llu messages.\n", files, (unsigned long long)messages);
    return EXIT_SUCCESS;
}

// The token is shown once and never stored: the hub keeps only its hash.
static int server_scim_token(void) {
    uint8_t secret[AUTH_TOKEN_SECRET_BYTES];
    uint8_t hash[AUTH_SECRET_HASH_BYTES];
    crypto_random_bytes(secret, sizeof(secret));
    auth_secret_hash(secret, hash);
    printf("SCIM bearer token (give it to your identity provider; shown once):\n\n    clack-scim-");
    for (size_t i = 0; i < sizeof(secret); i++) {
        printf("%02x", (unsigned)secret[i]);
    }
    printf("\n\nPut this in the configuration:\n\n    [scim]\n    token_hash = \"");
    for (size_t i = 0; i < sizeof(hash); i++) {
        printf("%02x", (unsigned)hash[i]);
    }
    printf("\"\n");
    crypto_wipe(secret, sizeof(secret));
    return EXIT_SUCCESS;
}

static int server_run(ServerArgs *args, const ServerConfig *config) {
    HubConfig hub_config = {0};
    server_config_to_hub(config, &hub_config);
    hub_config.reload_fn = server_config_reload;
    hub_config.reload_ctx = &args->source;
    Hub *hub = NULL;
    ErrCode err = hub_create(&hub_config, &hub);
    if (err != ERR_OK) {
        LOG_ERROR("could not start the hub: %s", err_str(err));
        return EXIT_FAILURE;
    }
    server_announce(hub, config);
    g_hub = hub;
    server_install_signals();
    err = hub_run(hub);
    LOG_INFO("hub stopping");
    // Restore default handlers before freeing what the handler points at.
    server_restore_signals();
    g_hub = NULL;
    hub_destroy(&hub);
    return (err == ERR_OK) ? EXIT_SUCCESS : EXIT_FAILURE;
}

static int server_dispatch(ServerArgs *args, const ServerConfig *config) {
    switch (args->command) {
    case SERVER_RUN: return server_run(args, config);
    case SERVER_HELP:
    case SERVER_VERSION: return EXIT_SUCCESS;  // Handled before loading.
    case SERVER_RESET_CODE: return server_reset_code(config, args->argument);
    case SERVER_CREATE_INVITE: return server_create_invite(config, args);
    case SERVER_REVOKE_INVITE: return server_revoke_invite(config, args->argument);
    case SERVER_LIST_INVITES: return server_list_invites(config);
    case SERVER_BACKUP: return server_backup(config, args->argument, false);
    case SERVER_VERIFY_BACKUP: return server_backup(config, args->argument, true);
    case SERVER_SET_ROLE: return server_set_role(config, args);
    case SERVER_AUDIT_JSONL: return server_audit(config, args->argument);
    case SERVER_VERIFY_AUDIT: return server_audit(config, NULL);
    case SERVER_EXPORT: return server_export(config, args);
    case SERVER_VERIFY_EXPORT: return server_verify_export(args->argument);
    case SERVER_SCIM_TOKEN: return server_scim_token();
    }
    return EXIT_FAILURE;
}

int main(int argc, char **argv) {
    const char *program = (argc > 0) ? argv[0] : "clack_server";
    char **settings = calloc((argc > 0) ? (size_t)argc : 1u, sizeof(char *));
    if (settings == NULL) {
        return EXIT_FAILURE;
    }
    ServerArgs args = {0};
    int status = EXIT_FAILURE;
    ServerConfig *config = calloc(1, sizeof(*config));  // Outlives the hub (borrowed paths).
    if (config == NULL || !server_parse_args(argc, argv, settings, &args)) {
        server_print_usage(program);
        status = 2;
        goto cleanup;
    }
    if (args.command == SERVER_HELP || args.command == SERVER_VERSION) {
        if (args.command == SERVER_HELP) {
            server_print_usage(program);
        } else {
            printf("clack_server %s (protocol v%u)\n", CLACK_SERVER_VERSION, PROTO_VERSION);
        }
        status = EXIT_SUCCESS;
        goto cleanup;
    }
    // SIGPIPE, the open-file limit, Winsock (config parsing checks addresses).
    plat_server_process_setup();
    char error[CONFIG_MAX_ERROR_BYTES] = {0};
    if (server_config_load(&args.source, config, error) != ERR_OK) {
        fprintf(stderr, "configuration error: %s\n", error);
        status = 2;
        goto cleanup;
    }
    log_set_level(config->log_level);
    if (crypto_init() != ERR_OK) {
        LOG_ERROR("libsodium initialisation failed");
        goto cleanup;
    }
    status = server_dispatch(&args, config);
cleanup:
    free(config);
    config = NULL;
    free(settings);
    settings = NULL;
    return status;
}
