#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hub/config/config.h"
#include "core/log.h"
#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "hub/hub.h"
#include "ops/hub_status.h"
#include "net/protocol.h"
#include "platform/plat_proc.h"
#include "platform/plat_reload.h"

#define SERVER_RELOAD_NAME_CHARS (2u * CRYPTO_SHA256_BYTES + 1u)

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
    SERVER_SET_ROLE,
    SERVER_AUDIT_JSONL,
    SERVER_VERIFY_AUDIT,
    SERVER_EXPORT,
    SERVER_VERIFY_EXPORT,
    SERVER_SCIM_TOKEN,
    SERVER_STATUS,
    SERVER_RELOAD,
} ServerCommand;

typedef struct {
    ServerCommand command;
    const char *argument;
    const char *expires;
    const char *max_uses;
    const char *role;
    const char *export_user;
    ServerConfigSource source;
} ServerArgs;

static Hub *g_hub = NULL;

static void server_on_signal(int signo) {
    if (g_hub == NULL) {
        return;
    }
#if defined(SIGHUP)
    if (signo == SIGHUP) {
        hub_request_reload(g_hub);
        return;
    }
#else
    (void)signo;
#endif
    hub_request_stop(g_hub);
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
            "  --status               Fetch /healthz and /metrics from the admin listener and print a summary\n"
            "  --reload               Windows: make the running hub re-read its configuration\n"
            "\n"
            "Commands (stop the hub first):\n"
            "  --export <file.zip> [--export-user <name>]\n"
            "                         Slack-compatible JSON export (E2EE content stays encrypted)\n"
            "  --version | --help\n"
            "\n"
            "SIGHUP (Windows: --reload) reloads rate limits, registration and the TLS certificate.\n\n",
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
    {"--status", SERVER_STATUS, false},
    {"--reload", SERVER_RELOAD, false},
};

static int server_take_command(ServerArgs *args, int argc, char **argv, int i) {
    for (size_t k = 0; k < sizeof(COMMAND_FLAGS) / sizeof(COMMAND_FLAGS[0]); k++) {
        const CommandFlag *c = &COMMAND_FLAGS[k];
        if (strcmp(argv[i], c->flag) != 0) {
            continue;
        }
        if (args->command != SERVER_RUN || (c->has_argument && i + 1 >= argc)) {
            return -1;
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

static ErrCode server_reload_name(const ServerConfig *config, char out[SERVER_RELOAD_NAME_CHARS]) {
    char identity[4096];
    ErrCode err = plat_reload_identity(config->db_path, identity, sizeof(identity));
    if (err != ERR_OK) {
        return err;
    }
    uint8_t digest[CRYPTO_SHA256_BYTES];
    crypto_sha256((ByteSlice){.ptr = (const uint8_t *)identity, .len = strlen(identity)}, digest);
    for (size_t i = 0; i < sizeof(digest); i++) {
        snprintf(&out[2u * i], 3, "%02x", (unsigned)digest[i]);
    }
    return ERR_OK;
}

static int server_reload(const ServerConfig *config) {
    char name[SERVER_RELOAD_NAME_CHARS];
    ErrCode err = server_reload_name(config, name);
    if (err == ERR_OK) {
        err = plat_reload_signal(name);
    }
    if (err == ERR_OK) {
        printf("Asked the hub using %s to reload. Its log says whether the settings were applied.\n", config->db_path);
        return EXIT_SUCCESS;
    }
    if (err == ERR_UNAVAILABLE) {
        fprintf(stderr, "--reload is for Windows; here use: systemctl reload clack-server, or kill -HUP <pid>\n");
    } else if (err == ERR_NOT_FOUND) {
        fprintf(stderr, "no running hub uses the database %s\n", config->db_path);
    } else if (err == ERR_FORBIDDEN) {
        fprintf(stderr, "not allowed to signal the hub; run this as administrator\n");
    } else {
        fprintf(stderr, "could not signal the hub: %s\n", err_str(err));
    }
    return EXIT_FAILURE;
}

#if defined(_WIN32)
static void server_on_reload(void *userdata) {
    hub_request_reload(userdata);
}

static PlatReload *server_listen_for_reload(Hub *hub, const ServerConfig *config) {
    char name[SERVER_RELOAD_NAME_CHARS];
    PlatReload *reload = NULL;
    ErrCode err = server_reload_name(config, name);
    if (err == ERR_OK) {
        err = plat_reload_listen(name, server_on_reload, hub, &reload);
    }
    if (err != ERR_OK) {
        LOG_WARN("--reload will not reach this hub: %s", err_str(err));
    }
    return reload;
}

static void server_install_signals(void) {
    signal(SIGINT, server_on_signal);
    signal(SIGTERM, server_on_signal);
}

static void server_restore_signals(void) {
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
}
#else
static PlatReload *server_listen_for_reload(Hub *hub, const ServerConfig *config) {
    (void)hub;
    (void)config;
    return NULL;
}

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
        printf("\nNo accounts yet. First invite (1 use, valid 7 days, shown only now):\n\n    ");
        server_print_code(code);
        printf("\n\nRevoke it with --revoke-invite if it leaks.\n\n");
        fflush(stdout);
        crypto_wipe(code, sizeof(code));
    }
}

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

static int server_status(const ServerConfig *config) {
    HubStatusSummary summary = {0};
    int http_code = 0;
    ErrCode err = hub_status_fetch(config->admin_host, config->admin_port, &summary, &http_code);
    if (err != ERR_OK) {
        const char *host = (config->admin_host[0] != '\0') ? config->admin_host : "127.0.0.1";
        uint16_t port = (config->admin_port != 0) ? config->admin_port : CONFIG_DEFAULT_ADMIN_PORT;
        fprintf(stderr, "could not reach clack_server admin listener at %s:%u (%s)\n", host, (unsigned)port,
                err_str(err));
        return EXIT_FAILURE;
    }
    char out[2048];
    size_t len = 0;
    if (hub_status_format(&summary, (int64_t)time(NULL), out, sizeof(out), &len) != ERR_OK) {
        fprintf(stderr, "could not format server status\n");
        return EXIT_FAILURE;
    }
    (void)fwrite(out, 1u, len, stdout);
    return (summary.is_healthy && http_code == 200) ? EXIT_SUCCESS : EXIT_FAILURE;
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
    PlatReload *reload = server_listen_for_reload(hub, config);
    err = hub_run(hub);
    LOG_INFO("hub stopping");
    plat_reload_close(&reload);
    server_restore_signals();
    g_hub = NULL;
    hub_destroy(&hub);
    return (err == ERR_OK) ? EXIT_SUCCESS : EXIT_FAILURE;
}

static int server_dispatch(ServerArgs *args, const ServerConfig *config) {
    switch (args->command) {
    case SERVER_RUN: return server_run(args, config);
    case SERVER_HELP:
    case SERVER_VERSION: return EXIT_SUCCESS;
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
    case SERVER_STATUS: return server_status(config);
    case SERVER_RELOAD: return server_reload(config);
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
    ServerConfig *config = calloc(1, sizeof(*config));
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
    plat_server_process_setup();
    char error[CONFIG_MAX_ERROR_BYTES] = {0};
    if (server_config_load(&args.source, config, error) != ERR_OK) {
        fprintf(stderr, "configuration error: %s\n", error);
        status = 2;
        goto cleanup;
    }
    log_set_level(config->log_level);
    log_set_format(config->log_format);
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
