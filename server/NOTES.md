# `server/` Notes

Each folder has its own `NOTES.md` with the notes for its files.

| Folder | What it holds |
|---|---|
| [hub/](hub/NOTES.md) | Event loop, connection lifecycle, packet dispatch, worker thread, rate limiter and config |
| [hub/config/](hub/config/NOTES.md) | Server configuration: settings registry, TOML parser, file/env/flag merging and reload |
| [storage/](storage/NOTES.md) | SQLite database, segment log, blob store, backups and retention |
| [features/auth/](features/auth/NOTES.md) | Sign-in, password and TOTP security, invites and guest visibility |
| [features/account/](features/account/NOTES.md) | Presence, user groups and profiles |
| [features/channels/](features/channels/NOTES.md) | Channels, membership, DMs and sender keys |
| [features/messaging/](features/messaging/NOTES.md) | Message history: sending, editing, deleting, syncing and backfill |
| [features/calls/](features/calls/NOTES.md) | Call and huddle signaling and the UDP relay |
| [features/media/](features/media/NOTES.md) | Blob uploads and downloads, custom emoji |
| [features/docs/](features/docs/NOTES.md) | Shared documents |
| [features/apps/](features/apps/NOTES.md) | Bots, slash commands, card actions and incoming webhooks |
| [features/productivity/](features/productivity/NOTES.md) | Pins, scheduled messages, bookmarks and sidebar sync |
| [enterprise/](enterprise/NOTES.md) | Roles, admin operations, moderation, SCIM, SSO, federation, audit log and admin exports |
| [ops/](ops/NOTES.md) | Loopback admin listener, metrics, live reload and the --status monitor |
| [export/](export/NOTES.md) | Offline Slack-compatible export and the clack_export tool |

## `main.c`
- **File overview:** clack_server: the hub. Loads the configuration (flags > CLACK_* env > --config TOML > defaults), runs the hub until SIGINT/SIGTERM, reloads live settings on SIGHUP, and offers a few operator subcommands.
- `SERVER_SET_ROLE,` — Part 21.
- `const char *argument;` — Name, code or directory for the command.
- `const char *expires;` — --expires (create-invite)
- `const char *max_uses;` — --max-uses (create-invite)
- `const char *role;` — --role (set-role)
- `const char *export_user;` — --export-user (export)
- `ServerConfigSource source;` — Settings flags only.
- `static Hub *g_hub = NULL;` — Set once before signals are installed; read by the handler only.
- `hub_request_reload(g_hub);` — Async-signal-safe.
- `hub_request_stop(g_hub);` — Async-signal-safe.
- `typedef struct {` — Arguments
- `static int server_take_command(ServerArgs *args, int argc, char **argv, int i) {` — Returns how many argv entries were consumed (0 = not a command flag, -1 = bad usage).
- `return -1;` — Two commands, or a missing argument.
- `static bool server_parse_args(int argc, char **argv, char **settings, ServerArgs *out) {` — Splits argv into the command and the settings flags (copied into `settings`, which has argc slots and lives as long as the process).
- `int n = server_config_flag_is_switch(argv[i]) ? 1 : 2;` — A settings flag and (unless it is a switch) its value.
- `static int server_reset_code(const ServerConfig *config, const char *user_name) {` — Commands
- `#if defined(_WIN32)` — Running the hub
- `static ErrCode server_reload_name(` — The hub is found by its database, the one thing two hubs cannot share. Hashed because event names are short and cannot contain backslashes.
- `static int server_reload(` — The configuration was already loaded by `main`, so a broken file is reported to the operator and the hub is not signalled.
- `plat_reload_close(&reload);` — Joins the waiting thread, so it cannot touch the hub after `hub_destroy`.
- `uint8_t key[AUTH_IDENTITY_PUBLIC_BYTES];` — Part 16: the public key federation peers pin ([federation] peers).
- `printf("\nNo accounts yet. First invite (1 use, valid 7 days, shown only now):\n\n    ");` — Printed (not logged) once, so the first admin can join.
- `static bool server_parse_role(const char *text, ProtoRole *out) {` — Part 21 commands
- `static int server_scim_token(void) {` — The token is shown once and never stored: the hub keeps only its hash.
- `server_restore_signals();` — Restore default handlers before freeing what the handler points at.
- `case SERVER_VERSION: return EXIT_SUCCESS;` — Handled before loading.
- `ServerConfig *config = calloc(1, sizeof(*config));` — Outlives the hub (borrowed paths).
- `plat_server_process_setup();` — SIGPIPE, the open-file limit, Winsock (config parsing checks addresses).
